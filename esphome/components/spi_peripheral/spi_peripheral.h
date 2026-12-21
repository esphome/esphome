#pragma once

#ifdef USE_ESP32

#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"

#include <atomic>
#include <span>

#include <driver/spi_slave.h>  // NOLINT
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

namespace esphome::spi_peripheral {

/// Standard CPOL/CPHA mode numbers.
enum class SPIMode : uint8_t {
  SPI_MODE_0 = 0,
  SPI_MODE_1 = 1,
  SPI_MODE_2 = 2,
  SPI_MODE_3 = 3,
};

class SPIPeripheralComponent;

/// One transaction slot. The driver's callbacks only get the transaction, so its `user` field points back here.
struct Slot {
  spi_slave_transaction_t trans;  // NOLINT
  SPIPeripheralComponent *self;
  uint8_t index;
};

/// What a transaction hook is told about the transaction it was called for.
struct TransactionInfo {
  /// The slot's receive buffer, at least transaction_size bytes long; null for the pre hook.
  const uint8_t *rx_data;
  /// Clock edges counted while CS was active; 0 for the pre hook. Can exceed transaction_size * 8.
  uint32_t bits;
  /// Index of the transaction slot, 0 to queue_depth - 1.
  uint8_t slot;
};

/// The device on a SPIPeripheralComponent bus. A peripheral has one controller, so a bus has one device.
class SPIPeripheralDevice {
 public:
  /// Called for each transaction in which at least one bit was clocked. `bits` is the clock edges counted
  /// while CS was active; `len` is the bytes of `data` that hold them, rounded up and at most
  /// transaction_size. A `bits` that is not a multiple of 8 means the last byte is incomplete; one above
  /// transaction_size * 8 means the rest of the transfer was lost. With a transaction_size of 64, ESP-IDF
  /// reports a transfer that is one bit short as complete. A transfer longer than the hardware
  /// buffer (SOC_SPI_MAXIMUM_BUFFER_SIZE bytes) continues in the next transaction on the original ESP32.
  /// Runs on the bus's pump task, not the main loop: hand work to the main loop with defer() and do
  /// not touch entities here. `data` is valid only during the call, since the slot is requeued as soon as it
  /// returns: copy the bytes for any work done later.
  virtual void on_bytes_received(const uint8_t *data, size_t len, uint32_t bits) = 0;
};

class SPIPeripheralComponent final : public Component {
 public:
  /// `slot_size` is the bytes of each slot buffer, see _slot_size() in __init__.py. `slot_storage` holds
  /// queue_depth slots and `pool` 2 * slot_size * queue_depth + 2 * transaction_size bytes: the receive and
  /// transmit slots, then the staged and the restart bytes. Both are static buffers from code generation.
  SPIPeripheralComponent(InternalGPIOPin *mosi_pin, InternalGPIOPin *miso_pin, InternalGPIOPin *clk_pin,
                         InternalGPIOPin *cs_pin, SPIMode mode, uint8_t transaction_size, uint8_t slot_size,
                         uint8_t queue_depth, spi_host_device_t host, std::span<Slot> slot_storage, uint8_t *pool)
      : mosi_pin_(mosi_pin),
        miso_pin_(miso_pin),
        clk_pin_(clk_pin),
        cs_pin_(cs_pin),
        rx_pool_(pool),
        tx_pool_(pool + static_cast<size_t>(slot_size) * queue_depth),
        next_tx_data_(pool + 2 * static_cast<size_t>(slot_size) * queue_depth),
        restart_data_(this->next_tx_data_ + transaction_size),
        host_(host),
        mode_(mode),
        transaction_size_(transaction_size),
        slot_size_(slot_size),
        queue_depth_(queue_depth) {
    this->slots_.init(slot_storage);
  }

  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::BUS; }

  void set_device(SPIPeripheralDevice *device) { this->device_ = device; }
#ifdef USE_SPI_PERIPHERAL_CLK_GLITCH_FILTER
  void set_clk_glitch_filter(bool enabled) { this->clk_glitch_filter_ = enabled; }
#endif

  /// Stages up to transaction_size bytes for the next slot the pump task requeues; safe from any task.
  /// A later call replaces bytes not yet picked up, and a slot requeued with nothing staged sends zeros.
  /// Staged bytes are clocked out queue_depth transactions later, behind the slots already queued, so this
  /// suits a continuous stream, not a reply to the transaction in progress.
  void stage_tx_bytes(const uint8_t *data, size_t len);

  /// From the post hook only: sets the bytes the slot loaded next sends, `len` at most transaction_size and zeros
  /// after them, and returns that slot's index. The bytes of a slot are read when it is loaded, so this is the
  /// way to answer the transaction that just ended in the next one. Bytes staged with stage_tx_bytes() are kept for
  /// the next slot requeued without bytes from this method.
  uint8_t set_next_tx_bytes(const uint8_t *data, size_t len);

  /// Drops the queued slots, including the loaded one, and queues them again with `len` bytes (at most
  /// transaction_size) in slot 0, which is loaded first. Call it from the main loop while CS is inactive: a
  /// transfer that starts during the restart is cut short, so the controller must be waiting, for example for a
  /// handshake. It runs on the pump task, after the transfer if one has started since the call; finished
  /// transactions are still delivered.
  /// Does nothing until the bus has started, after every component's setup().
  void restart_tx(const uint8_t *data, size_t len);

  /// Whether the controller holds CS active now.
  bool is_selected() const { return !this->cs_pin_->digital_read(); }

  /// Runs in the SPI interrupt, also while flash is busy: code in IRAM and data in RAM only, no logging,
  /// heap or blocking.
  using TransactionHook = InstanceCallback<void(const TransactionInfo &)>;

  /// `pre` runs once a slot is loaded and ready to be clocked, `post` once a transaction ends; either
  /// may be {}. A controller that waits for a handshake pin raised in `pre` never clocks into a slot
  /// that is not loaded yet (up to 23 us after the previous transaction on an ESP32-S3).
  /// Set them in the device's setup() at the latest: the interrupt reads them without a lock.
  void set_transaction_hooks(TransactionHook pre, TransactionHook post) {
    this->pre_hook_ = pre;
    this->post_hook_ = post;
  }

 protected:
  static void pump_task(void *param);
  esp_err_t queue_(spi_slave_transaction_t *trans);  // NOLINT
  void requeue_(spi_slave_transaction_t *trans);     // NOLINT
  void deliver_(spi_slave_transaction_t *trans);     // NOLINT
  void fill_tx_(size_t idx);
  bool has_result_() const { return this->completed_total_.load(std::memory_order_acquire) != this->handled_total_; }
  spi_slave_transaction_t *take_result_();  // NOLINT
  void restart_();
  void queue_slots_();
  static void IRAM_ATTR s_post_setup_cb_(spi_slave_transaction_t *trans);  // NOLINT
  static void IRAM_ATTR s_post_trans_cb_(spi_slave_transaction_t *trans);  // NOLINT

  InternalGPIOPin *mosi_pin_;
  InternalGPIOPin *miso_pin_;
  InternalGPIOPin *clk_pin_;
  InternalGPIOPin *cs_pin_;
  SPIPeripheralDevice *device_{nullptr};
  uint8_t *rx_pool_;
  uint8_t *tx_pool_;
  // transaction_size bytes each, guarded by tx_lock_.
  uint8_t *next_tx_data_;
  uint8_t *restart_data_;
  spi_host_device_t host_;

  StaticFixedVector<Slot> slots_;

  TransactionHook pre_hook_{};
  TransactionHook post_hook_{};

  // Guards the staged and restart bytes and preset_slots_ between the callers, the pump task and the interrupt.
  portMUX_TYPE tx_lock_ = portMUX_INITIALIZER_UNLOCKED;
  // Slots whose bytes set_next_tx_bytes() set; the pump task leaves them alone until the slot is loaded.
  uint32_t preset_slots_{0};

  // Wakes the pump task: a transaction ended, or restart_tx() was called. Its own semaphore, so a wake can never
  // end a wait in the device's on_bytes_received().
  SemaphoreHandle_t wake_{nullptr};
  StaticSemaphore_t wake_storage_;

  // Each has one writer: queued_total_ the pump task (and setup()), the others the post_trans interrupt.
  // When a completion brings completed_total_ up to queued_total_, no slot is left for the hardware.
  std::atomic<uint32_t> queued_total_{0};
  std::atomic<uint32_t> completed_total_{0};
  // Finished transactions the pump task has taken; only that task uses it.
  uint32_t handled_total_{0};
  std::atomic<uint32_t> queue_empty_count_{0};
  // Main loop only.
  uint32_t queue_empty_reported_{0};
  RateLimiter<10000> queue_empty_warning_;

  SPIMode mode_;
  uint8_t transaction_size_;
  uint8_t slot_size_;
  uint8_t queue_depth_;
  // Guarded by tx_lock_, like the bytes they count.
  uint8_t next_tx_len_{0};
  uint8_t restart_len_{0};
  std::atomic<uint8_t> restart_pending_{0};
  // The slot whose post hook is running.
  uint8_t completing_slot_{0};
  // The slot the pump task handles next.
  uint8_t next_result_slot_{0};
#ifdef USE_SPI_PERIPHERAL_CLK_GLITCH_FILTER
  bool clk_glitch_filter_{false};
#endif
};

}  // namespace esphome::spi_peripheral

#endif  // USE_ESP32
