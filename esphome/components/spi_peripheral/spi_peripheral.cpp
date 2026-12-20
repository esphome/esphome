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
  peripheral_config.flags = 0;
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
  if (this->clk_glitch_filter_) {
    gpio_pin_glitch_filter_config_t filter_config = {};
    filter_config.clk_src = GLITCH_FILTER_CLK_SRC_DEFAULT;
    filter_config.gpio_num = this->clk_pin_->get_pin_num();
    gpio_glitch_filter_handle_t filter = nullptr;
    err = gpio_new_pin_glitch_filter(&filter_config, &filter);
    if (err == ESP_OK)
      err = gpio_glitch_filter_enable(filter);
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "Clock glitch filter failed: %s", esp_err_to_name(err));
      spi_slave_free(this->host_);  // NOLINT
      this->mark_failed(LOG_STR("Clock glitch filter failed"));
      return;
    }
  }
#endif

  // On the core that runs the SPI interrupt, so restart_() never races it. It waits for start_().
  if (xTaskCreatePinnedToCore(&SPIPeripheralComponent::pump_task, "spi_peripheral", PUMP_TASK_STACK_SIZE, this,
                              PUMP_TASK_PRIORITY, &this->pump_task_handle_, xPortGetCoreID()) != pdPASS) {
    // Without the pump task nothing drains the queue, so release the host and pins.
    spi_slave_free(this->host_);  // NOLINT
    this->mark_failed(LOG_STR("Pump task creation failed"));
  }
}

// Slots are queued only once every component is set up, so the device's hooks never run before
// its own setup().
void SPIPeripheralComponent::loop() {
  if (!App.is_setup_complete())
    return;
  this->disable_loop();
  this->start_();
}

void SPIPeripheralComponent::start_() {
  // Every slot is queued up front so the hardware always has one loaded.
  for (uint8_t i = 0; i < this->queue_depth_; i++) {
    Slot *slot = this->slots_.emplace_back();
    slot->self = this;
    slot->index = i;
    slot->trans = {};
    slot->trans.length = static_cast<size_t>(this->slot_size_) * 8;
    slot->trans.rx_buffer = &this->rx_pool_[i * this->slot_size_];
    slot->trans.tx_buffer = &this->tx_pool_[i * this->slot_size_];
    slot->trans.user = slot;

    esp_err_t err = this->queue_(&slot->trans);
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "Queueing transaction failed: %s", esp_err_to_name(err));
      spi_slave_free(this->host_);  // NOLINT
      this->mark_failed(LOG_STR("Queueing transaction failed"));
      return;
    }
  }

  xTaskNotifyGive(this->pump_task_handle_);
}

void SPIPeripheralComponent::stage_tx_bytes(const uint8_t *data, size_t len) {
  len = std::min<size_t>(len, this->transaction_size_);
  taskENTER_CRITICAL(&this->tx_lock_);
  std::memcpy(this->next_tx_data_.data(), data, len);
  this->next_tx_len_ = len;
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
  std::memcpy(this->restart_data_.data(), data, len);
  this->restart_len_ = len;
  taskEXIT_CRITICAL(&this->tx_lock_);
  this->restart_pending_.store(1, std::memory_order_release);
  // The pump task runs on this core above the main loop, so it is blocked here. Wake it only from its own wait,
  // not from one in the device's on_bytes_received(); after that it sees the request on its next pass.
  if (this->pump_waiting_.load(std::memory_order_acquire) != 0)
    xTaskAbortDelay(this->pump_task_handle_);
}

// This and the other pump task functions run from IRAM: waiting for flash there delays the interrupt on the
// same core and the requeue, and back-to-back transfers are lost.
//
// Counts the slot before queueing it, so the interrupt never sees more completions than slots.
esp_err_t IRAM_ATTR SPIPeripheralComponent::queue_(spi_slave_transaction_t *trans) {  // NOLINT
  const uint32_t queued = this->queued_total_.load(std::memory_order_relaxed);
  this->queued_total_.store(queued + 1, std::memory_order_release);
  esp_err_t err = spi_slave_queue_trans(this->host_, trans, portMAX_DELAY);  // NOLINT
  if (err != ESP_OK)
    this->queued_total_.store(queued, std::memory_order_release);
  return err;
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
  std::memcpy(tx_ptr, this->next_tx_data_.data(), staged_len);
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
    const uint32_t left =
        this->queued_total_.load(std::memory_order_relaxed) - this->completed_total_.load(std::memory_order_relaxed);
    ESP_LOGE(TAG, "Requeueing transaction failed: %s; %" PRIu32 " of %u slots left", esp_err_to_name(err), left,
             this->queue_depth_);
  }
}

// Pump task. With the interrupt disabled by the reset, every slot is either finished or dropped.
void SPIPeripheralComponent::restart_() {
  this->restart_pending_.store(0, std::memory_order_relaxed);
  spi_slave_queue_reset(this->host_);                                   // NOLINT
  spi_slave_transaction_t *trans;                                       // NOLINT
  while (spi_slave_get_trans_result(this->host_, &trans, 0) == ESP_OK)  // NOLINT
    this->deliver_(trans);

  uint8_t *tx_ptr = this->tx_pool_;
  taskENTER_CRITICAL(&this->tx_lock_);
  const size_t len = this->restart_len_;
  std::memcpy(tx_ptr, this->restart_data_.data(), len);
  std::memset(tx_ptr + len, 0, this->slot_size_ - len);
  this->preset_slots_ = 1;
  taskEXIT_CRITICAL(&this->tx_lock_);

  // All slots are counted first: the interrupt loads slot 0 at once and may finish it before the
  // others are queued, which would otherwise count as the queue running empty.
  const uint32_t completed = this->queued_total_.load(std::memory_order_relaxed);
  this->completed_total_.store(completed, std::memory_order_release);
  this->queued_total_.store(completed + this->queue_depth_, std::memory_order_release);
  for (Slot &slot : this->slots_) {
    this->fill_tx_(slot.index);
    esp_err_t err = spi_slave_queue_trans(this->host_, &slot.trans, portMAX_DELAY);  // NOLINT
    if (err != ESP_OK) {
      this->queued_total_.fetch_sub(1, std::memory_order_release);
      ESP_LOGE(TAG, "Requeueing transaction failed: %s", esp_err_to_name(err));
    }
  }
}

// Interrupt context, after the slot is loaded and before the controller can clock it.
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
  }
  if (self->post_hook_.is_set()) {
    self->completing_slot_ = slot->index;
    slot->self->post_hook_.invoke(TransactionInfo{static_cast<const uint8_t *>(trans->rx_buffer),
                                                  static_cast<uint32_t>(trans->trans_len), slot->index});
  }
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
  ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
  uint32_t burst = 0;
  while (true) {
    // A transfer may have started since restart_tx(); its result wakes this task to try again.
    if (self->restart_pending_.load(std::memory_order_acquire) != 0 && !self->is_selected())
      self->restart_();
    spi_slave_transaction_t *trans;                                      // NOLINT
    esp_err_t err = spi_slave_get_trans_result(self->host_, &trans, 0);  // NOLINT
    if (err == ESP_ERR_TIMEOUT) {
      burst = 0;
      self->pump_waiting_.store(1, std::memory_order_release);
      err = spi_slave_get_trans_result(self->host_, &trans, portMAX_DELAY);  // NOLINT
      self->pump_waiting_.store(0, std::memory_order_release);
      if (err == ESP_ERR_TIMEOUT)
        continue;  // woken by restart_tx()
    }
    if (err != ESP_OK) {
      ESP_LOGW(TAG, "Reading transaction result failed: %s", esp_err_to_name(err));
      vTaskDelay(1);
      continue;
    }

    // With no slot left, the hardware ignores the controller until the next requeue.
    const uint32_t empty = self->queue_empty_count_.load(std::memory_order_relaxed);
    if (empty != self->queue_empty_reported_ && self->queue_empty_warning_.allow(millis())) {
      ESP_LOGW(TAG, "Transaction queue ran empty (%" PRIu32 " times); transfers in the gap are lost", empty);
      self->queue_empty_reported_ = empty;
    }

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
