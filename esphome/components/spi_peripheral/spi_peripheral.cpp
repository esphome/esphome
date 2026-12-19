#include "spi_peripheral.h"
#include "esphome/core/log.h"

#include <algorithm>
#include <cstring>

namespace esphome::spi_peripheral {

ESPHOME_LOG_TAG(TAG, "spi_peripheral");

static constexpr size_t PUMP_TASK_STACK_SIZE = 4096;
// Above the main loop task, so a finished slot is requeued promptly.
static constexpr UBaseType_t PUMP_TASK_PRIORITY = 5;

void SPIPeripheralComponent::setup() {
  this->mosi_pin_->setup();
  this->miso_pin_->setup();
  this->clk_pin_->setup();
  this->cs_pin_->setup();

  spi_bus_config_t bus_config = {};
  bus_config.mosi_io_num = this->mosi_pin_->get_pin_num();
  bus_config.miso_io_num = this->miso_pin_->get_pin_num();
  bus_config.sclk_io_num = this->clk_pin_->get_pin_num();
  bus_config.quadwp_io_num = -1;
  bus_config.quadhd_io_num = -1;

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

  const size_t pool_bytes = static_cast<size_t>(this->transaction_size_) * this->queue_depth_;
  this->rx_pool_.init(pool_bytes);
  this->tx_pool_.init(pool_bytes);
  for (size_t i = 0; i < pool_bytes; i++) {
    this->rx_pool_.push_back(0);
    this->tx_pool_.push_back(0);
  }

  // Every slot is queued up front so the hardware always has one loaded.
  this->transactions_.init(this->queue_depth_);
  this->slot_contexts_.init(this->queue_depth_);
  for (uint8_t i = 0; i < this->queue_depth_; i++) {
    SlotContext &slot_ctx = this->slot_contexts_.emplace_back(SlotContext{this, i});
    spi_slave_transaction_t &trans = this->transactions_.emplace_back();  // NOLINT
    trans.length = static_cast<size_t>(this->transaction_size_) * 8;
    trans.rx_buffer = &this->rx_pool_[i * this->transaction_size_];
    trans.tx_buffer = &this->tx_pool_[i * this->transaction_size_];
    trans.user = &slot_ctx;

    err = spi_slave_queue_trans(this->host_, &trans, portMAX_DELAY);  // NOLINT
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "Queueing transaction failed: %s", esp_err_to_name(err));
      spi_slave_free(this->host_);  // NOLINT
      this->mark_failed(LOG_STR("Queueing transaction failed"));
      return;
    }
  }

  if (xTaskCreate(&SPIPeripheralComponent::pump_task_, "spi_peripheral", PUMP_TASK_STACK_SIZE, this, PUMP_TASK_PRIORITY,
                  &this->pump_task_handle_) != pdPASS) {
    // Without the pump task nothing drains the queue, so release the host and pins.
    spi_slave_free(this->host_);  // NOLINT
    this->mark_failed(LOG_STR("Pump task creation failed"));
  }
}

void SPIPeripheralComponent::stage_tx_bytes(const uint8_t *data, size_t len) {
  len = std::min<size_t>(len, this->transaction_size_);
  std::memcpy(this->next_tx_data_.data(), data, len);
  // Release: the bytes must be visible to the pump task before the length is.
  this->next_tx_len_.store(len, std::memory_order_release);
}

void SPIPeripheralComponent::requeue_(spi_slave_transaction_t *trans) {  // NOLINT
  const size_t idx = static_cast<SlotContext *>(trans->user)->index;
  auto *tx_ptr = &this->tx_pool_[idx * this->transaction_size_];

  const size_t staged_len = this->next_tx_len_.exchange(0, std::memory_order_acquire);
  if (staged_len > 0) {
    std::memcpy(tx_ptr, this->next_tx_data_.data(), staged_len);
    std::memset(tx_ptr + staged_len, 0, this->transaction_size_ - staged_len);
  }

  esp_err_t err = spi_slave_queue_trans(this->host_, trans, portMAX_DELAY);  // NOLINT
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "Requeueing transaction failed: %s", esp_err_to_name(err));
  }
}

// Interrupt context, after the slot is loaded and before the controller can clock it.
void IRAM_ATTR SPIPeripheralComponent::s_post_setup_cb_(spi_slave_transaction_t *trans) {  // NOLINT
  const auto *slot = static_cast<SlotContext *>(trans->user);
  if (slot->self->pre_hook_.is_set()) {
    slot->self->pre_hook_.invoke(TransactionInfo{nullptr, 0, slot->index});
  }
}

// Interrupt context, after a transaction ends and before the pump task sees it.
void IRAM_ATTR SPIPeripheralComponent::s_post_trans_cb_(spi_slave_transaction_t *trans) {  // NOLINT
  const auto *slot = static_cast<SlotContext *>(trans->user);
  if (slot->self->post_hook_.is_set()) {
    slot->self->post_hook_.invoke(TransactionInfo{static_cast<const uint8_t *>(trans->rx_buffer),
                                                  static_cast<uint32_t>(trans->trans_len), slot->index});
  }
}

void SPIPeripheralComponent::pump_task_(void *param) {
  auto *self = static_cast<SPIPeripheralComponent *>(param);
  while (true) {
    spi_slave_transaction_t *trans;                                                  // NOLINT
    esp_err_t err = spi_slave_get_trans_result(self->host_, &trans, portMAX_DELAY);  // NOLINT
    if (err != ESP_OK) {
      ESP_LOGW(TAG, "Reading transaction result failed: %s", esp_err_to_name(err));
      continue;
    }

    // trans_len counts every clock edge while CS was active and can exceed the buffer; a partial
    // last byte is passed on so the device can reject it.
    const uint32_t bits = trans->trans_len;
    const size_t len = std::min<size_t>((bits + 7) / 8, self->transaction_size_);
    if (self->device_ != nullptr && bits > 0) {
      self->device_->on_bytes_received(static_cast<const uint8_t *>(trans->rx_buffer), len, bits);
    }

    self->requeue_(trans);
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
  if (this->device_ == nullptr) {
    ESP_LOGW(TAG, "No device attached; received bytes are dropped");
  }
}

}  // namespace esphome::spi_peripheral
