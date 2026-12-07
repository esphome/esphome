#include "spi_peripheral.h"
#include "esphome/core/log.h"

#include <algorithm>
#include <cstring>

namespace esphome::spi_peripheral {

ESPHOME_LOG_TAG(TAG, "spi_peripheral");

static constexpr size_t PUMP_TASK_STACK_SIZE = 4096;
// Above the main loop task: it only ever blocks waiting on the SPI hardware, so running it
// promptly when a transaction completes matters more than loop() fairness.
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

  // DMA requires rx_buffer/tx_buffer to start on a 4-byte boundary and be a multiple of 4
  // bytes long (the transaction struct's rx_buffer doc comment); transaction_size
  // can be as small as 1 byte and is capped at 64-72, so DMA buys nothing here and its
  // alignment requirement only gets in the way - confirmed on real hardware, where
  // SPI_DMA_CH_AUTO made spi_slave_queue_trans fail with ESP_ERR_NO_MEM for a 1-byte buffer.  // NOLINT
  esp_err_t err = spi_slave_initialize(this->host_, &bus_config, &peripheral_config, SPI_DMA_DISABLED);  // NOLINT
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "spi_slave_initialize failed: %s", esp_err_to_name(err));  // NOLINT
    this->mark_failed();
    return;
  }

  // Sized once here from the (possibly per-instance, under MULTI_CONF) config values; never
  // reallocated afterwards.
  const size_t pool_bytes = static_cast<size_t>(this->transaction_size_) * this->queue_depth_;
  this->rx_pool_.init(pool_bytes);
  this->tx_pool_.init(pool_bytes);
  for (size_t i = 0; i < pool_bytes; i++) {
    this->rx_pool_.push_back(0);
    this->tx_pool_.push_back(0);
  }

  // Pre-queue every slot up front so the hardware always has a transaction ready; the pump
  // task keeps re-queuing each slot as soon as it completes.
  this->transactions_.init(this->queue_depth_);
  this->slot_contexts_.init(this->queue_depth_);
  for (size_t i = 0; i < this->queue_depth_; i++) {
    // Constructed first and at its final address (slot_contexts_ never reallocates after
    // init()), so trans.user below can point at it directly.
    SlotContext &slot_ctx = this->slot_contexts_.emplace_back(SlotContext{this, i});

    spi_slave_transaction_t &trans = this->transactions_.emplace_back();  // NOLINT
    trans.length = static_cast<size_t>(this->transaction_size_) * 8;
    trans.rx_buffer = &this->rx_pool_[i * this->transaction_size_];
    trans.tx_buffer = &this->tx_pool_[i * this->transaction_size_];
    trans.user = &slot_ctx;

    esp_err_t queue_err = spi_slave_queue_trans(this->host_, &trans, portMAX_DELAY);  // NOLINT
    if (queue_err != ESP_OK) {
      ESP_LOGE(TAG, "spi_slave_queue_trans failed: %s", esp_err_to_name(queue_err));  // NOLINT
      spi_slave_free(this->host_);                                                    // NOLINT
      this->mark_failed();
      return;
    }
  }

  if (xTaskCreate(&SPIPeripheralComponent::pump_task_, "spi_peripheral", PUMP_TASK_STACK_SIZE, this, PUMP_TASK_PRIORITY,
                  &this->pump_task_handle_) != pdPASS) {
    ESP_LOGE(TAG, "Failed to create transaction pump task");
    // Nothing will ever call spi_slave_get_trans_result() to drain the queued transactions  // NOLINT
    // without the pump task, so the bus is unusable either way - release it rather than
    // leave ESP-IDF holding the host and pins for a component that's marked failed.
    spi_slave_free(this->host_);  // NOLINT
    this->mark_failed();
  }
}

void SPIPeripheralComponent::stage_tx_bytes(const uint8_t *data, size_t len) {
  len = std::min(len, this->next_tx_data_.size());
  std::memcpy(this->next_tx_data_.data(), data, len);
  // Release: the copy above must be visible to the pump task before it observes the new
  // length (acquired in requeue_() below).
  this->next_tx_len_.store(len, std::memory_order_release);
}

void SPIPeripheralComponent::requeue_(spi_slave_transaction_t *trans) {  // NOLINT
  const size_t idx = static_cast<SlotContext *>(trans->user)->index;
  auto *tx_ptr = &this->tx_pool_[idx * this->transaction_size_];

  const size_t staged_len = this->next_tx_len_.exchange(0, std::memory_order_acquire);
  if (staged_len > 0) {
    std::memcpy(tx_ptr, this->next_tx_data_.data(), staged_len);
    if (staged_len < this->transaction_size_) {
      std::memset(tx_ptr + staged_len, 0, this->transaction_size_ - staged_len);
    }
  }

  esp_err_t err = spi_slave_queue_trans(this->host_, trans, portMAX_DELAY);  // NOLINT
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "spi_slave_queue_trans failed: %s", esp_err_to_name(err));  // NOLINT
  }
}

// Real interrupt context: no logging, no heap, no blocking. Fired right after the SPI
// registers are loaded with this slot's data, before the controller can clock it out.
void IRAM_ATTR SPIPeripheralComponent::s_post_setup_cb_(spi_slave_transaction_t *trans) {  // NOLINT
  auto *self = static_cast<SlotContext *>(trans->user)->self;
  if (self->pre_hook_ != nullptr) {
    self->pre_hook_(self->hook_ctx_);
  }
}

// Real interrupt context: no logging, no heap, no blocking. Fired right after a transaction
// completes, before requeue_() runs (which happens later, from the pump task).
void IRAM_ATTR SPIPeripheralComponent::s_post_trans_cb_(spi_slave_transaction_t *trans) {  // NOLINT
  auto *self = static_cast<SlotContext *>(trans->user)->self;
  if (self->post_hook_ != nullptr) {
    self->post_hook_(self->hook_ctx_);
  }
}

void SPIPeripheralComponent::pump_task_(void *param) {
  auto *self = static_cast<SPIPeripheralComponent *>(param);
  while (true) {
    spi_slave_transaction_t *trans;                                                  // NOLINT
    esp_err_t err = spi_slave_get_trans_result(self->host_, &trans, portMAX_DELAY);  // NOLINT
    if (err != ESP_OK) {
      ESP_LOGW(TAG, "spi_slave_get_trans_result failed: %s", esp_err_to_name(err));  // NOLINT
      continue;
    }

    // trans_len counts every clock edge seen while CS was active, so it can exceed the buffer
    // when the controller clocks extra bits; only transaction_size_ bytes were ever stored.
    const size_t len = std::min<size_t>(trans->trans_len / 8, self->transaction_size_);
    if (self->device_ != nullptr && len > 0) {
      self->device_->on_bytes_received(static_cast<const uint8_t *>(trans->rx_buffer), len);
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
                "  Host: SPI%u_HOST",
                static_cast<unsigned>(this->mode_), this->transaction_size_, this->queue_depth_,
                static_cast<unsigned>(this->host_) + 1);
  ESP_LOGCONFIG(TAG, "  Device driver attached: %s", YESNO(this->device_ != nullptr));
  if (this->device_ == nullptr) {
    ESP_LOGW(TAG, "No device driver attached; received bytes will be dropped");
  }
  if (this->is_failed()) {
    ESP_LOGE(TAG, "Setup failed");
  }
}

}  // namespace esphome::spi_peripheral
