#pragma once

#ifdef USE_ESP32

#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"

#include <atomic>
#include <span>

#include <driver/spi_slave.h>  // NOLINT
#include <freertos/FreeRTOS.h>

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

/// Called on the main loop as `(data, len, bits)` for each transaction in which at least one bit was clocked, in
/// order, so it can update entities. `bits` is the clock edges counted while CS was active; `len` is the bytes of
/// `data` that hold them, rounded up and at most transaction_size. A `bits` that is not a multiple of 8 means the
/// last byte is incomplete; one above transaction_size * 8 means the rest of the transfer was lost. With a
/// transaction_size of 64, ESP-IDF reports a transfer that is one bit short as complete. A transfer longer than the
/// hardware buffer (SOC_SPI_MAXIMUM_BUFFER_SIZE bytes) continues in the next transaction on the original ESP32.
/// `data` is valid only during the call. Transactions that arrive while rx_queue_size are waiting are dropped and
/// counted.
using ReceiveCallback = InstanceCallback<void(const uint8_t *data, size_t len, uint32_t bits)>;

class SPIPeripheralComponent final : public Component {
  static constexpr uint8_t NO_SLOT = 0xFF;

 public:
  /// `slot_size` is the bytes of each slot buffer, see _slot_size() in __init__.py. `slot_storage` holds
  /// queue_depth slots. `pool` holds the receive and transmit slots, the staged and the restart bytes
  /// (transaction_size each), then rx_records records of record_size() bytes. Both are static buffers from code
  /// generation.
  SPIPeripheralComponent(InternalGPIOPin *mosi_pin, InternalGPIOPin *miso_pin, InternalGPIOPin *clk_pin,
                         InternalGPIOPin *cs_pin, SPIMode mode, uint8_t transaction_size, uint8_t slot_size,
                         uint8_t queue_depth, uint16_t rx_records, spi_host_device_t host, std::span<Slot> slot_storage,
                         uint8_t *pool)
      : mosi_pin_(mosi_pin),
        miso_pin_(miso_pin),
        clk_pin_(clk_pin),
        cs_pin_(cs_pin),
        rx_pool_(pool),
        tx_pool_(pool + static_cast<size_t>(slot_size) * queue_depth),
        next_tx_data_(pool + 2 * static_cast<size_t>(slot_size) * queue_depth),
        restart_data_(this->next_tx_data_ + transaction_size),
        records_(this->restart_data_ + transaction_size),
        host_(host),
        rx_records_(rx_records),
        mode_(mode),
        transaction_size_(transaction_size),
        slot_size_(slot_size),
        queue_depth_(queue_depth) {
    this->slots_.init(slot_storage);
  }

  /// Bytes of one receive record: the bit count, then transaction_size bytes, rounded up to 4.
  static constexpr size_t record_size(uint8_t transaction_size) { return (4 + transaction_size + 3) & ~size_t{3}; }

  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::BUS; }

  /// The one receiver of the bus: a peripheral has one controller. For example
  /// `bus->set_receive_callback(bind_method<&MyDevice::on_bytes_received>(this))`. Set it in setup() at the latest;
  /// transactions received while none is set are dropped.
  void set_receive_callback(ReceiveCallback callback) { this->receive_cb_ = callback; }
#ifdef USE_SPI_PERIPHERAL_CLK_GLITCH_FILTER
  void set_clk_glitch_filter(bool enabled) { this->clk_glitch_filter_ = enabled; }
#endif

  /// Stages up to transaction_size bytes for the next transaction loaded, the one after the transaction loaded
  /// now, unless the post hook sets that one; safe from any task. A later call replaces bytes not taken yet, and a
  /// transaction with nothing staged sends zeros. A reply that must follow a given transaction is set from the
  /// post hook with set_next_tx_bytes().
  void stage_tx_bytes(const uint8_t *data, size_t len);

  /// From the post hook only: sets the bytes of the slot loaded next, `len` at most transaction_size and zeros
  /// after them, and returns that slot's index. Staged bytes then wait for the transaction after it.
  uint8_t set_next_tx_bytes(const uint8_t *data, size_t len);

  /// Drops the queued slots, including the loaded one, and queues them again with `len` bytes (at most
  /// transaction_size) in slot 0, which is loaded first. Call it from the main loop. It runs at once while CS is
  /// inactive, or in this component's loop() once the transfer in progress ends. A transfer that starts during
  /// the restart itself is cut short, so the controller must be waiting, for example for a handshake. Does
  /// nothing until the bus has started.
  void restart_tx(const uint8_t *data, size_t len);

  /// Whether the controller holds CS active now.
  bool is_selected() const { return !this->cs_pin_->digital_read(); }

  /// Runs in the SPI interrupt, also while flash is busy: code in IRAM and data in RAM only, no logging,
  /// heap or blocking. Fill it with a static IRAM_ATTR function, `{this, &MyDevice::post_hook}` with
  /// `static void IRAM_ATTR post_hook(void *self, const TransactionInfo &info)`, not with bind_method(),
  /// whose helper function is in flash.
  using TransactionHook = InstanceCallback<void(const TransactionInfo &)>;

  /// `pre` runs once a slot is loaded and ready to be clocked, `post` once a transaction ends; either
  /// may be {}. A controller that waits for a handshake pin raised in `pre` never clocks into a slot
  /// that is not loaded yet. Set them in setup() at the latest: the interrupt reads them without a lock,
  /// so a call once the bus has started is ignored.
  void set_transaction_hooks(TransactionHook pre, TransactionHook post);

 protected:
  void fill_tx_(uint8_t idx);
  void record_rx_(const Slot &slot);
  void start_queue_();
  void drain_records_();
  void restart_now_();
  void count_queue_error_();
  static void IRAM_ATTR s_post_setup_cb_(spi_slave_transaction_t *trans);  // NOLINT
  static void IRAM_ATTR s_post_trans_cb_(spi_slave_transaction_t *trans);  // NOLINT

  InternalGPIOPin *mosi_pin_;
  InternalGPIOPin *miso_pin_;
  InternalGPIOPin *clk_pin_;
  InternalGPIOPin *cs_pin_;
  uint8_t *rx_pool_;
  uint8_t *tx_pool_;
  // transaction_size bytes each, guarded by tx_lock_.
  uint8_t *next_tx_data_;
  uint8_t *restart_data_;
  // Ring of receive records: the interrupt writes at rec_head_, the main loop reads at rec_tail_.
  uint8_t *records_;
  spi_host_device_t host_;

  StaticFixedVector<Slot> slots_;

  TransactionHook pre_hook_{};
  TransactionHook post_hook_{};
  ReceiveCallback receive_cb_{};

  // Guards the staged and restart bytes between the callers, the main loop and the interrupt.
  portMUX_TYPE tx_lock_ = portMUX_INITIALIZER_UNLOCKED;

  std::atomic<uint16_t> rec_head_{0};
  std::atomic<uint16_t> rec_tail_{0};
  uint16_t rx_records_;
  // Interrupt only: transactions dropped because the ring was full, and queue calls that failed.
  std::atomic<uint32_t> rx_dropped_{0};
  std::atomic<uint32_t> queue_errors_{0};
  // Main loop only.
  uint32_t rx_dropped_reported_{0};
  uint32_t queue_errors_reported_{0};
  RateLimiter<10000> drop_warning_;

  SPIMode mode_;
  uint8_t transaction_size_;
  uint8_t slot_size_;
  uint8_t queue_depth_;
  // Guarded by tx_lock_, like the bytes they count.
  uint8_t next_tx_len_{0};
  uint8_t restart_len_{0};
  // Main loop only: a restart_tx() waiting for CS to go inactive.
  uint8_t restart_pending_{0};
  // Interrupt only, or the main loop with the interrupt disabled by a queue reset.
  // The slots still to queue after slot 0 at a start, the finished slot to record and requeue once the next
  // one is loaded, the slot whose post hook is running and whether it set the next slot's bytes.
  uint8_t next_unqueued_{0};
  uint8_t finished_slot_{NO_SLOT};
  uint8_t completing_slot_{0};
  uint8_t next_tx_set_{0};
#ifdef USE_SPI_PERIPHERAL_CLK_GLITCH_FILTER
  bool clk_glitch_filter_{false};
#endif
};

}  // namespace esphome::spi_peripheral

#endif  // USE_ESP32
