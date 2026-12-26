#ifdef USE_ESP32

#include "spi_peripheral.h"
#include "esphome/core/application.h"
#include "esphome/core/gpio_pin.h"
#include "esphome/core/log.h"

#include <driver/gpio.h>
#ifdef USE_SPI_PERIPHERAL_CLK_GLITCH_FILTER
#include <driver/gpio_filter.h>
#endif
#include <esp_private/spi_slave_internal.h>  // NOLINT: declares spi_slave_queue_reset() and spi_slave_queue_trans_isr()

#include <algorithm>
#include <cstring>

namespace esphome::spi_peripheral {

ESPHOME_LOG_TAG(TAG, "spi_peripheral");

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
  // The interrupt requeues each slot itself, so the driver keeps no results.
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
    // Bytes staged during setup() go out in the first transaction.
    this->fill_tx_(0);
    this->start_queue_();
  }

  if (this->restart_pending_ != 0 && !this->is_selected())
    this->restart_now_();

  this->drain_records_();

  const uint32_t dropped = this->rx_dropped_.load(std::memory_order_relaxed);
  const uint32_t errors = this->queue_errors_.load(std::memory_order_relaxed);
  if (dropped != this->rx_dropped_reported_ || errors != this->queue_errors_reported_) {
    if (!this->drop_warning_.allow(App.get_loop_component_start_time()))
      return;  // tried again on the next loop
    if (dropped != this->rx_dropped_reported_) {
      ESP_LOGW(TAG, "Receive queue full: %" PRIu32 " transactions dropped", dropped);
    }
    if (errors != this->queue_errors_reported_) {
      ESP_LOGE(TAG, "Requeueing a transaction failed %" PRIu32 " times", errors);
    }
    this->rx_dropped_reported_ = dropped;
    this->queue_errors_reported_ = errors;
  }
  if (this->restart_pending_ == 0)
    this->disable_loop();  // the interrupt wakes it for the next record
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
  std::memcpy(tx_ptr, data, len);
  std::memset(tx_ptr + len, 0, this->slot_size_ - len);
  this->next_tx_set_ = 1;
  return idx;
}

void SPIPeripheralComponent::restart_tx(const uint8_t *data, size_t len) {
  if (this->slots_.empty() || this->is_failed())
    return;  // not started yet, or failed
  len = std::min<size_t>(len, this->transaction_size_);
  taskENTER_CRITICAL(&this->tx_lock_);
  std::memcpy(this->restart_data_, data, len);
  this->restart_len_ = static_cast<uint8_t>(len);
  taskEXIT_CRITICAL(&this->tx_lock_);
  if (!this->is_selected()) {
    this->restart_now_();
    return;
  }
  // A transfer is in progress: loop() restarts once it ends.
  this->restart_pending_ = 1;
  this->enable_loop();
}

// Main loop, while CS is inactive.
void SPIPeripheralComponent::restart_now_() {
  this->restart_pending_ = 0;
  // Disables the interrupt until start_queue_() queues slot 0 again.
  spi_slave_queue_reset(this->host_);  // NOLINT
  // A slot that ended just before the reset is recorded here, as the interrupt would have.
  if (this->finished_slot_ != NO_SLOT)
    this->record_rx_(this->slots_[this->finished_slot_]);
  taskENTER_CRITICAL(&this->tx_lock_);
  const size_t len = this->restart_len_;
  std::memcpy(this->tx_pool_, this->restart_data_, len);
  taskEXIT_CRITICAL(&this->tx_lock_);
  std::memset(this->tx_pool_ + len, 0, this->slot_size_ - len);
  this->start_queue_();
}

// Main loop, with the interrupt not running and slot 0's bytes set: queues slot 0, the one call ESP-IDF
// needs to start the interrupt. The interrupt queues the other slots once slot 0 is loaded, and from then on
// requeues every slot itself, so the slots stay in index order.
void SPIPeripheralComponent::start_queue_() {
  this->finished_slot_ = NO_SLOT;
  this->next_unqueued_ = 1;
  esp_err_t err = spi_slave_queue_trans(this->host_, &this->slots_[0].trans, 0);  // NOLINT
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Queueing transaction failed: %s", esp_err_to_name(err));
  }
}

// Takes the staged bytes, or zeros, for a slot about to be loaded: from the interrupt when the slot before it
// ends, or from loop() for slot 0 at the start.
void IRAM_ATTR SPIPeripheralComponent::fill_tx_(uint8_t idx) {
  uint8_t *tx_ptr = &this->tx_pool_[idx * this->slot_size_];
  portENTER_CRITICAL_SAFE(&this->tx_lock_);
  const size_t staged_len = this->next_tx_len_;
  std::memcpy(tx_ptr, this->next_tx_data_, staged_len);
  this->next_tx_len_ = 0;
  portEXIT_CRITICAL_SAFE(&this->tx_lock_);
  std::memset(tx_ptr + staged_len, 0, this->slot_size_ - staged_len);
}

// The only writer of the ring: the interrupt, or the main loop with the interrupt disabled.
void IRAM_ATTR SPIPeripheralComponent::record_rx_(const Slot &slot) {
  // trans_len counts every clock edge while CS was active and can exceed the buffer; a partial
  // last byte is passed on so the device can reject it.
  const uint32_t bits = slot.trans.trans_len;
  if (bits == 0 || !this->receive_cb_.is_set())
    return;
  const uint16_t head = this->rec_head_.load(std::memory_order_relaxed);
  const uint16_t next = head + 1 == this->rx_records_ ? 0 : head + 1;
  if (next == this->rec_tail_.load(std::memory_order_acquire)) {
    this->rx_dropped_.store(this->rx_dropped_.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
  } else {
    uint8_t *rec = &this->records_[head * record_size(this->transaction_size_)];
    std::memcpy(rec, &bits, sizeof(bits));
    std::memcpy(rec + sizeof(bits), slot.trans.rx_buffer, std::min<size_t>((bits + 7) / 8, this->transaction_size_));
    this->rec_head_.store(next, std::memory_order_release);
  }
  this->enable_loop_soon_any_context();
}

void SPIPeripheralComponent::set_transaction_hooks(TransactionHook pre, TransactionHook post) {
  if (!this->slots_.empty()) {
    ESP_LOGW(TAG, "Transaction hooks set after the bus started; ignored");
    return;
  }
  this->pre_hook_ = pre;
  this->post_hook_ = post;
}

void SPIPeripheralComponent::drain_records_() {
  uint16_t tail = this->rec_tail_.load(std::memory_order_relaxed);
  const uint16_t head = this->rec_head_.load(std::memory_order_acquire);
  while (tail != head) {
    const uint8_t *rec = &this->records_[tail * record_size(this->transaction_size_)];
    uint32_t bits;
    std::memcpy(&bits, rec, sizeof(bits));
    // The interrupt checked the callback when it recorded this; it can have been cleared since.
    if (this->receive_cb_.is_set())
      this->receive_cb_.invoke(rec + sizeof(bits), std::min<size_t>((bits + 7) / 8, this->transaction_size_), bits);
    tail = tail + 1 == this->rx_records_ ? 0 : tail + 1;
    this->rec_tail_.store(tail, std::memory_order_release);
  }
}

// Interrupt context. Wakes the loop, which logs the error even on a bus with no receive callback.
void IRAM_ATTR SPIPeripheralComponent::count_queue_error_() {
  this->queue_errors_.store(this->queue_errors_.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
  this->enable_loop_soon_any_context();
}

// Interrupt context, once the slot is loaded and started: the controller can clock it from here. The work for
// the slot that just ended is done here, not in its post callback, so it does not delay this load.
void IRAM_ATTR SPIPeripheralComponent::s_post_setup_cb_(spi_slave_transaction_t *trans) {  // NOLINT
  const auto *slot = static_cast<Slot *>(trans->user);
  auto *self = slot->self;
  // First, so a handshake line rises as soon as the slot is loaded.
  if (self->pre_hook_.is_set()) {
    self->pre_hook_.invoke(TransactionInfo{nullptr, 0, slot->index});
  }
  while (self->next_unqueued_ < self->queue_depth_) {
    if (spi_slave_queue_trans_isr(self->host_, &self->slots_[self->next_unqueued_].trans) != ESP_OK)  // NOLINT
      self->count_queue_error_();
    self->next_unqueued_++;
  }
  if (self->finished_slot_ != NO_SLOT) {
    Slot &done = self->slots_[self->finished_slot_];
    self->finished_slot_ = NO_SLOT;
    self->record_rx_(done);
    // Behind every other slot, so the slots stay in index order.
    if (spi_slave_queue_trans_isr(self->host_, &done.trans) != ESP_OK)  // NOLINT
      self->count_queue_error_();
  }
}

// Interrupt context, after a transaction ends and before the driver loads the next slot.
void IRAM_ATTR SPIPeripheralComponent::s_post_trans_cb_(spi_slave_transaction_t *trans) {  // NOLINT
  const auto *slot = static_cast<Slot *>(trans->user);
  auto *self = slot->self;
  if (self->post_hook_.is_set()) {
    self->completing_slot_ = slot->index;
    self->next_tx_set_ = 0;
    self->post_hook_.invoke(TransactionInfo{static_cast<const uint8_t *>(trans->rx_buffer),
                                            static_cast<uint32_t>(trans->trans_len), slot->index});
  }
  if (self->next_tx_set_ == 0) {
    self->fill_tx_((slot->index + 1) % self->queue_depth_);
  } else {
    self->next_tx_set_ = 0;
  }
  self->finished_slot_ = slot->index;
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
                "  Receive queue size: %u\n"
                "  Host: SPI%u_HOST\n"
                "  Receiver set: %s",
                static_cast<unsigned>(this->mode_), this->transaction_size_, this->queue_depth_,
                static_cast<unsigned>(this->rx_records_ - 1), static_cast<unsigned>(this->host_) + 1,
                YESNO(this->receive_cb_.is_set()));
#ifdef USE_SPI_PERIPHERAL_CLK_GLITCH_FILTER
  ESP_LOGCONFIG(TAG, "  Clock glitch filter: %s", YESNO(this->clk_glitch_filter_));
#endif
  if (!this->receive_cb_.is_set() && !this->post_hook_.is_set()) {
    ESP_LOGW(TAG, "No receive callback or post hook set; received bytes are dropped");
  }
}

}  // namespace esphome::spi_peripheral

#endif  // USE_ESP32
