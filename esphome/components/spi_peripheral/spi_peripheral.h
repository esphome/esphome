#pragma once

#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"

#include <array>
#include <atomic>

#include <driver/spi_slave.h>  // NOLINT
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <soc/soc_caps.h>

namespace esphome::spi_peripheral {

/// Standard CPOL/CPHA mode numbers.
enum class SPIMode : uint8_t {
  SPI_MODE_0 = 0,
  SPI_MODE_1 = 1,
  SPI_MODE_2 = 2,
  SPI_MODE_3 = 3,
};

/// What a transaction hook is told about the transaction it was called for.
struct TransactionInfo {
  /// The slot's receive buffer, transaction_size bytes long; null for the pre hook.
  const uint8_t *rx_data;
  /// Clock edges counted while CS was active; 0 for the pre hook. Can exceed transaction_size * 8.
  uint32_t bits;
  /// Index of the transaction slot, 0 to queue_depth - 1.
  uint8_t slot;
};

/// The device on a SPIPeripheralComponent bus. A peripheral has one controller, so a bus has one device.
class SPIPeripheralDevice {
 public:
  /// Called from the bus's pump task (not an interrupt) for each transaction in which at least one bit
  /// was clocked. `bits` is the clock edges counted while CS was active; `len` is the bytes of `data` that
  /// hold them, rounded up and at most transaction_size. A `bits` that is not a multiple of 8 means the
  /// last byte is incomplete; one above transaction_size * 8 means the rest of the transfer was lost.
  virtual void on_bytes_received(const uint8_t *data, size_t len, uint32_t bits) = 0;
};

class SPIPeripheralComponent final : public Component {
 public:
  SPIPeripheralComponent(InternalGPIOPin *mosi_pin, InternalGPIOPin *miso_pin, InternalGPIOPin *clk_pin,
                         InternalGPIOPin *cs_pin, SPIMode mode, uint8_t transaction_size, uint8_t queue_depth,
                         spi_host_device_t host)
      : mosi_pin_(mosi_pin),
        miso_pin_(miso_pin),
        clk_pin_(clk_pin),
        cs_pin_(cs_pin),
        host_(host),
        mode_(mode),
        transaction_size_(transaction_size),
        queue_depth_(queue_depth) {}

  void setup() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::BUS; }

  void set_device(SPIPeripheralDevice *device) { this->device_ = device; }

  /// Stages up to transaction_size bytes for the next slot the pump task requeues; safe from any task.
  /// A later call replaces bytes not yet picked up. They are clocked out queue_depth transactions
  /// later, behind the slots already queued, so this suits a continuous stream, not a reply to the
  /// transaction in progress.
  void stage_tx_bytes(const uint8_t *data, size_t len);

  /// Runs in the SPI interrupt: IRAM only, no logging, heap or blocking.
  using TransactionHook = InstanceCallback<void(const TransactionInfo &)>;

  /// `pre` runs once a slot is loaded and ready to be clocked, `post` once a transaction ends; either
  /// may be {}. A controller that waits for a handshake pin raised in `pre` never clocks into a slot
  /// that is not loaded yet (up to 23 us after the previous transaction on an ESP32-S3).
  void set_transaction_hooks(TransactionHook pre, TransactionHook post) {
    this->pre_hook_ = pre;
    this->post_hook_ = post;
  }

 protected:
  // The driver's callbacks only get the transaction, so each slot's `user` field points here.
  struct SlotContext {
    SPIPeripheralComponent *self;
    uint8_t index;
  };

  static void pump_task_(void *param);
  void requeue_(spi_slave_transaction_t *trans);                           // NOLINT
  static void IRAM_ATTR s_post_setup_cb_(spi_slave_transaction_t *trans);  // NOLINT
  static void IRAM_ATTR s_post_trans_cb_(spi_slave_transaction_t *trans);  // NOLINT

  InternalGPIOPin *mosi_pin_;
  InternalGPIOPin *miso_pin_;
  InternalGPIOPin *clk_pin_;
  InternalGPIOPin *cs_pin_;
  SPIPeripheralDevice *device_{nullptr};
  TaskHandle_t pump_task_handle_{nullptr};
  spi_host_device_t host_;

  // Sized once in setup() from the per-instance config.
  FixedVector<spi_slave_transaction_t> transactions_;  // NOLINT
  FixedVector<SlotContext> slot_contexts_;
  FixedVector<uint8_t> rx_pool_;
  FixedVector<uint8_t> tx_pool_;

  TransactionHook pre_hook_{};
  TransactionHook post_hook_{};

  std::atomic<size_t> next_tx_len_{0};
  std::array<uint8_t, SOC_SPI_MAXIMUM_BUFFER_SIZE> next_tx_data_{};

  SPIMode mode_;
  uint8_t transaction_size_;
  uint8_t queue_depth_;
};

}  // namespace esphome::spi_peripheral
