#ifdef USE_ESP32

#include "spi_peripheral.h"
#include "esphome/core/application.h"
#include "esphome/core/gpio_pin.h"
#include "esphome/core/log.h"

#include <driver/gpio.h>
#ifdef USE_SPI_PERIPHERAL_CLK_GLITCH_FILTER
#include <driver/gpio_filter.h>
#endif
#include <esp_private/spi_slave_internal.h>  // NOLINT: declares spi_slave_queue_reset()

#include <algorithm>
#include <cstring>

namespace esphome::spi_peripheral {

ESPHOME_LOG_TAG(TAG, "spi_peripheral");

// Holds the device's on_bytes_received() and a log line; about 800 bytes were used on an ESP32-S3.
static constexpr size_t PUMP_TASK_STACK_SIZE = 4096;
// Above the main loop task, so a finished slot is requeued promptly.
static constexpr UBaseType_t PUMP_TASK_PRIORITY = 5;
// Results handled back to back before the pump task gives the main loop a tick, so a controller
// that never pauses cannot starve it.
static constexpr uint32_t PUMP_BURST_MAX = 64;

void SPIPeripheralComponent::setup() {
  // MOSI and MISO are left to the driver: set up as outputs here, they would drive the lines.
  this->clk_pin_->setup();
  this->cs_pin_->setup();

  spi_bus_config_t bus_config = {};
  bus_config.mosi_io_num = this->mosi_pin_->get_pin_num();
  bus_config.miso_io_num = this->miso_pin_->get_pin_num();
  bus_config.sclk_io_num = this->clk_pin_->get_pin_num();
  bus_config.quadwp_io_num = -1;
  bus_config.quadhd_io_num = -1;
#ifdef __OPTIMIZE__
  // Flash writes (preferences, OTA) would otherwise hold the interrupt off and stall the queue. Without
  // optimization the interrupt calls inline functions that end up in flash, so there it has to wait.
  bus_config.intr_flags = ESP_INTR_FLAG_IRAM;
#endif

  spi_slave_interface_config_t peripheral_config = {};  // NOLINT
  peripheral_config.mode = static_cast<uint8_t>(this->mode_);
  peripheral_config.spics_io_num = this->cs_pin_->get_pin_num();
  peripheral_config.queue_size = this->queue_depth_;
  // The pump task is woken through wake_ instead, which restart_tx() can also give.
  peripheral_config.flags = SPI_SLAVE_NO_RETURN_RESULT;  // NOLINT
  peripheral_config.post_setup_cb = &SPIPeripheralComponent::s_post_setup_cb_;
  peripheral_config.post_trans_cb = &SPIPeripheralComponent::s_post_trans_cb_;

  // DMA needs 4-byte aligned buffers a multiple of 4 bytes long, which a 1-byte transaction is not.
  esp_err_t err = spi_slave_initialize(this->host_, &bus_config, &peripheral_config, SPI_DMA_DISABLED);  // NOLINT
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Bus init failed: %s", esp_err_to_name(err));
    this->mark_failed(LOG_STR("Bus init failed"));
    return;
  }

  gpio_set_drive_capability(this->miso_pin_->get_pin_num(), this->miso_pin_->get_drive_strength());

#ifdef USE_SPI_PERIPHERAL_CLK_GLITCH_FILTER
  gpio_glitch_filter_handle_t filter = nullptr;
  if (this->clk_glitch_filter_) {
    gpio_pin_glitch_filter_config_t filter_config = {};
    filter_config.clk_src = GLITCH_FILTER_CLK_SRC_DEFAULT;
    filter_config.gpio_num = this->clk_pin_->get_pin_num();
    err = gpio_new_pin_glitch_filter(&filter_config, &filter);
    if (err == ESP_OK)
      err = gpio_glitch_filter_enable(filter);
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "Clock glitch filter failed: %s", esp_err_to_name(err));
      if (filter != nullptr)
        gpio_del_glitch_filter(filter);
      spi_slave_free(this->host_);  // NOLINT
      this->mark_failed(LOG_STR("Clock glitch filter failed"));
      return;
    }
  }
#endif

  this->wake_ = xSemaphoreCreateBinaryStatic(&this->wake_storage_);
  // On the core that runs the SPI interrupt, so restart_() never races it. It waits for loop() to start it.
  if (xTaskCreatePinnedToCore(&SPIPeripheralComponent::pump_task, "spi_peripheral", PUMP_TASK_STACK_SIZE, this,
                              PUMP_TASK_PRIORITY, nullptr, xPortGetCoreID()) != pdPASS) {
    // Without the pump task nothing drains the queue, so release the host and pins.
#ifdef USE_SPI_PERIPHERAL_CLK_GLITCH_FILTER
    if (filter != nullptr) {
      gpio_glitch_filter_disable(filter);
      gpio_del_glitch_filter(filter);
    }
#endif
    spi_slave_free(this->host_);  // NOLINT
    this->mark_failed(LOG_STR("Pump task creation failed"));
  }
}

void SPIPeripheralComponent::loop() {
  if (this->slots_.empty()) {
    // Slots are queued only once every component is set up, so the device's hooks never run before
    // its own setup().
    if (!App.is_setup_complete())
      return;
    for (uint8_t i = 0; i < this->queue_depth_; i++) {
      Slot *slot = this->slots_.emplace_back();
      slot->self = this;
      slot->index = i;
      slot->trans = {};
      slot->trans.length = static_cast<size_t>(this->slot_size_) * 8;
      slot->trans.rx_buffer = &this->rx_pool_[i * this->slot_size_];
      slot->trans.tx_buffer = &this->tx_pool_[i * this->slot_size_];
      slot->trans.user = slot;
    }
    // Before the pump task runs: from then on the interrupt can wake this loop again.
    this->disable_loop();
    // The pump task queues them: from here, a slot that finishes early could be requeued ahead of the others.
    xSemaphoreGive(this->wake_);
    return;
  }
  // The interrupt wakes this loop when the queue runs empty. Logged here, not on the pump task, so the warning
  // also reaches log listeners when the logger keeps no buffer for other tasks.
  const uint32_t empty = this->queue_empty_count_.load(std::memory_order_relaxed);
  if (empty != this->queue_empty_reported_) {
    if (!this->queue_empty_warning_.allow(App.get_loop_component_start_time()))
      return;  // tried again on the next loop
    ESP_LOGW(TAG, "Transaction queue ran empty (%" PRIu32 " times); transfers in the gap are lost", empty);
    this->queue_empty_reported_ = empty;
  }
  this->disable_loop();
}

void SPIPeripheralComponent::stage_tx_bytes(const uint8_t *data, size_t len) {
  len = std::min<size_t>(len, this->transaction_size_);
  taskENTER_CRITICAL(&this->tx_lock_);
  std::memcpy(this->next_tx_data_, data, len);
  this->next_tx_len_ = static_cast<uint8_t>(len);
  taskEXIT_CRITICAL(&this->tx_lock_);
}

uint8_t IRAM_ATTR SPIPeripheralComponent::set_next_tx_bytes(const uint8_t *data, size_t len) {
  // Slots are queued and loaded in index order, also after a restart.
  const uint8_t idx = (this->completing_slot_ + 1) % this->queue_depth_;
  uint8_t *tx_ptr = &this->tx_pool_[idx * this->slot_size_];
  len = std::min<size_t>(len, this->transaction_size_);
  portENTER_CRITICAL_ISR(&this->tx_lock_);
  std::memcpy(tx_ptr, data, len);
  std::memset(tx_ptr + len, 0, this->slot_size_ - len);
  this->preset_slots_ |= 1UL << idx;
  portEXIT_CRITICAL_ISR(&this->tx_lock_);
  return idx;
}

void SPIPeripheralComponent::restart_tx(const uint8_t *data, size_t len) {
  if (this->slots_.empty() || this->is_failed())
    return;  // not started yet, or failed
  len = std::min<size_t>(len, this->transaction_size_);
  taskENTER_CRITICAL(&this->tx_lock_);
  std::memcpy(this->restart_data_, data, len);
  this->restart_len_ = static_cast<uint8_t>(len);
  this->restart_pending_.store(1, std::memory_order_relaxed);
  taskEXIT_CRITICAL(&this->tx_lock_);
  xSemaphoreGive(this->wake_);
}

// This and the other pump task functions run from IRAM: waiting for flash there delays the interrupt on the
// same core and the requeue, and back-to-back transfers are lost.
//
// Counts the slot before queueing it, so the interrupt never sees more completions than slots.
//
// Queueing cannot fail here: the transaction never changes and the queue always has room for it. A failure
// would leave the slot out of the index order take_result_() relies on, so it is only logged, not recovered.
esp_err_t IRAM_ATTR SPIPeripheralComponent::queue_(spi_slave_transaction_t *trans) {  // NOLINT
  this->queued_total_.store(this->queued_total_.load(std::memory_order_relaxed) + 1, std::memory_order_release);
  return spi_slave_queue_trans(this->host_, trans, portMAX_DELAY);  // NOLINT
}

// Writes the staged bytes, or zeros, into a slot about to be queued, unless set_next_tx_bytes() set them.
void IRAM_ATTR SPIPeripheralComponent::fill_tx_(size_t idx) {
  uint8_t *tx_ptr = &this->tx_pool_[idx * this->slot_size_];
  taskENTER_CRITICAL(&this->tx_lock_);
  if ((this->preset_slots_ & (1UL << idx)) != 0) {
    taskEXIT_CRITICAL(&this->tx_lock_);
    return;
  }
  const size_t staged_len = this->next_tx_len_;
  std::memcpy(tx_ptr, this->next_tx_data_, staged_len);
  this->next_tx_len_ = 0;
  // A slot with nothing staged sends zeros, not the bytes it sent last time. Inside the lock, or a
  // post hook presetting this slot meanwhile would have its bytes zeroed.
  std::memset(tx_ptr + staged_len, 0, this->slot_size_ - staged_len);
  taskEXIT_CRITICAL(&this->tx_lock_);
}

void IRAM_ATTR SPIPeripheralComponent::requeue_(spi_slave_transaction_t *trans) {  // NOLINT
  this->fill_tx_(static_cast<Slot *>(trans->user)->index);
  esp_err_t err = this->queue_(trans);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Requeueing transaction failed: %s", esp_err_to_name(err));
  }
}

// Pump task. With the interrupt disabled by the reset, every slot is either finished or dropped.
void SPIPeripheralComponent::restart_() {
  spi_slave_queue_reset(this->host_);  // NOLINT
  while (this->has_result_())
    this->deliver_(this->take_result_());
  this->next_result_slot_ = 0;

  uint8_t *tx_ptr = this->tx_pool_;
  taskENTER_CRITICAL(&this->tx_lock_);
  // Cleared with the bytes taken, so a restart_tx() during the drain above is not run a second time.
  this->restart_pending_.store(0, std::memory_order_relaxed);
  const size_t len = this->restart_len_;
  std::memcpy(tx_ptr, this->restart_data_, len);
  std::memset(tx_ptr + len, 0, this->slot_size_ - len);
  this->preset_slots_ = 1;
  taskEXIT_CRITICAL(&this->tx_lock_);
  this->queue_slots_();
}

// Pump task, with nothing queued: queues every slot in index order.
void SPIPeripheralComponent::queue_slots_() {
  // All slots are counted first: the interrupt loads slot 0 at once and may finish it before the
  // others are queued, which would otherwise count as the queue running empty.
  const uint32_t completed = this->queued_total_.load(std::memory_order_relaxed);
  this->completed_total_.store(completed, std::memory_order_release);
  this->handled_total_ = completed;
  this->queued_total_.store(completed + this->queue_depth_, std::memory_order_release);
  for (Slot &slot : this->slots_) {
    this->fill_tx_(slot.index);
    esp_err_t err = spi_slave_queue_trans(this->host_, &slot.trans, portMAX_DELAY);  // NOLINT
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "Queueing transaction failed: %s", esp_err_to_name(err));
    }
  }
}

// Interrupt context, once the slot is loaded and started: the controller can clock it from here.
void IRAM_ATTR SPIPeripheralComponent::s_post_setup_cb_(spi_slave_transaction_t *trans) {  // NOLINT
  const auto *slot = static_cast<Slot *>(trans->user);
  // Only this interrupt sets the bit, or restart_() with it disabled, so most transactions need no lock.
  if ((slot->self->preset_slots_ & (1UL << slot->index)) != 0) {
    portENTER_CRITICAL_ISR(&slot->self->tx_lock_);
    slot->self->preset_slots_ &= ~(1UL << slot->index);
    portEXIT_CRITICAL_ISR(&slot->self->tx_lock_);
  }
  if (slot->self->pre_hook_.is_set()) {
    slot->self->pre_hook_.invoke(TransactionInfo{nullptr, 0, slot->index});
  }
}

// Interrupt context, after a transaction ends and before the pump task sees it.
void IRAM_ATTR SPIPeripheralComponent::s_post_trans_cb_(spi_slave_transaction_t *trans) {  // NOLINT
  const auto *slot = static_cast<Slot *>(trans->user);
  auto *self = slot->self;
  const uint32_t completed = self->completed_total_.load(std::memory_order_relaxed) + 1;
  self->completed_total_.store(completed, std::memory_order_release);
  if (self->queued_total_.load(std::memory_order_acquire) == completed) {
    self->queue_empty_count_.store(self->queue_empty_count_.load(std::memory_order_relaxed) + 1,
                                   std::memory_order_relaxed);
    self->enable_loop_soon_any_context();
  }
  if (self->post_hook_.is_set()) {
    self->completing_slot_ = slot->index;
    slot->self->post_hook_.invoke(TransactionInfo{static_cast<const uint8_t *>(trans->rx_buffer),
                                                  static_cast<uint32_t>(trans->trans_len), slot->index});
  }
  BaseType_t woken = pdFALSE;
  xSemaphoreGiveFromISR(self->wake_, &woken);
  if (woken == pdTRUE)
    portYIELD_FROM_ISR();
}

// Slots finish in index order, so the count of finished slots says which ones they are.
spi_slave_transaction_t *IRAM_ATTR SPIPeripheralComponent::take_result_() {  // NOLINT
  Slot &slot = this->slots_[this->next_result_slot_];
  this->next_result_slot_ = (this->next_result_slot_ + 1) % this->queue_depth_;
  this->handled_total_++;
  return &slot.trans;
}

void IRAM_ATTR SPIPeripheralComponent::deliver_(spi_slave_transaction_t *trans) {  // NOLINT
  // trans_len counts every clock edge while CS was active and can exceed the buffer; a partial
  // last byte is passed on so the device can reject it.
  const uint32_t bits = trans->trans_len;
  const size_t len = std::min<size_t>((bits + 7) / 8, this->transaction_size_);
  if (this->device_ != nullptr && bits > 0) {
    this->device_->on_bytes_received(static_cast<const uint8_t *>(trans->rx_buffer), len, bits);
  }
}

void IRAM_ATTR SPIPeripheralComponent::pump_task(void *param) {
  auto *self = static_cast<SPIPeripheralComponent *>(param);
  // The first wake comes from loop(), with the slots set up. No slot is preset, so bytes staged during setup()
  // go out in the first transaction.
  xSemaphoreTake(self->wake_, portMAX_DELAY);
  self->queue_slots_();
  uint32_t burst = 0;
  while (true) {
    // A transfer may have started since restart_tx(); its result wakes this task to try again.
    if (self->restart_pending_.load(std::memory_order_acquire) != 0 && !self->is_selected())
      self->restart_();
    if (!self->has_result_()) {
      // A wake left from a result already handled returns at once and lets nothing else run, so only a
      // wait that blocks starts a new burst.
      if (xSemaphoreTake(self->wake_, 0) != pdTRUE) {
        burst = 0;
        xSemaphoreTake(self->wake_, portMAX_DELAY);
      }
      continue;
    }

    spi_slave_transaction_t *trans = self->take_result_();  // NOLINT
    self->deliver_(trans);
    self->requeue_(trans);
    if (++burst >= PUMP_BURST_MAX) {
      burst = 0;
      vTaskDelay(1);
    }
  }
}

void SPIPeripheralComponent::dump_config() {
  ESP_LOGCONFIG(TAG, "SPI Peripheral Bus:");
  LOG_PIN("  MOSI Pin: ", this->mosi_pin_);
  LOG_PIN("  MISO Pin: ", this->miso_pin_);
  LOG_PIN("  CLK Pin: ", this->clk_pin_);
  LOG_PIN("  CS Pin: ", this->cs_pin_);
  ESP_LOGCONFIG(TAG,
                "  Mode: %u\n"
                "  Transaction size: %u\n"
                "  Queue depth: %u\n"
                "  Host: SPI%u_HOST\n"
                "  Device attached: %s",
                static_cast<unsigned>(this->mode_), this->transaction_size_, this->queue_depth_,
                static_cast<unsigned>(this->host_) + 1, YESNO(this->device_ != nullptr));
#ifdef USE_SPI_PERIPHERAL_CLK_GLITCH_FILTER
  ESP_LOGCONFIG(TAG, "  Clock glitch filter: %s", YESNO(this->clk_glitch_filter_));
#endif
  if (this->device_ == nullptr && !this->post_hook_.is_set()) {
    ESP_LOGW(TAG, "No device attached; received bytes are dropped");
  }
}

}  // namespace esphome::spi_peripheral

#endif  // USE_ESP32
