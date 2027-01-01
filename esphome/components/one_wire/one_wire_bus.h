#pragma once

#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include <vector>

namespace esphome::one_wire {

class OneWireBus {
 public:
  /// Write a word to the bus. LSB first.
  virtual void write8(uint8_t val) = 0;

  /// Write a 64 bit unsigned integer to the bus. LSB first.
  virtual void write64(uint64_t val) = 0;

  /// Write a command to the bus that addresses all devices by skipping the ROM.
  /// Returns true if a device presence pulse is detected.
  bool skip();

  /// Read an 8 bit word from the bus.
  virtual uint8_t read8() = 0;

  /// Read one byte, returning false when the bus could not deliver it. Buses that can tell a failed read
  /// from an idle-high byte override this; the default keeps read8()'s behavior.
  virtual bool read8_checked(uint8_t &value) {
    value = this->read8();
    return true;
  }

  /// Read an 64-bit unsigned integer from the bus.
  virtual uint64_t read64() = 0;

  /// Select a specific address on the bus for the following command.
  bool select(uint64_t address);

  /// Whether the bus can hold the 1-Wire line high with a strong pull-up during high-current operations.
  virtual bool supports_strong_pullup() const { return false; }

  /// Enable or disable the strong pull-up. Returns true when the bus supports it and applied the request.
  virtual bool enable_strong_pullup(bool enabled) { return false; }

  /// Try to reserve the bus for an operation that needs exclusive access, for example a conversion that
  /// needs the strong pull-up. Any other 1-Wire traffic would cancel the strong pull-up, so it has to wait.
  /// Buses that share a 1-Wire master (the channels of a DS2482-800, for example) share one reservation.
  virtual bool try_reserve() {
    if (this->reserved_)
      return false;
    this->reserved_ = true;
    return true;
  }

  /// Release a reservation made with try_reserve().
  virtual void release_reservation() { this->reserved_ = false; }

  /// True while the bus (or the 1-Wire master it shares) is reserved.
  virtual bool is_reserved() const { return this->reserved_; }

  /// Return the list of found devices.
  const std::vector<uint64_t> &get_devices();

  /// Search for 1-Wire devices on the bus.
  void search();

  /// Let search_again() look for up to \p count devices. Reserves the memory for them, so call it from setup() only.
  void expect_devices(uint8_t count) {
    if (count <= this->expected_count_)
      return;
    this->expected_count_ = count;
    this->devices_.reserve(count);
  }

  /// Start a search for expected devices that did not answer at boot. It reads one device per main loop iteration, and
  /// starts at most every 30 s for all devices on the bus together.
  ///
  /// New devices are only added behind the known ones, and only if those still answer in the same order. So an
  /// index never changes its device. Otherwise the list stays as it is.
  /// @param now App.get_loop_component_start_time()
  void search_again(uint32_t now);

  bool is_searching() const { return this->search_pass_ != SearchPass::SEARCH_PASS_NONE; }

  /// The number of devices that can be used. During a search, get_devices() can contain more, not confirmed yet.
  size_t get_device_count() const { return this->is_searching() ? this->known_count_ : this->devices_.size(); }

  /// Get the description string for this model.
  const LogString *get_model_str(uint8_t model);

 protected:
  enum class SearchPass : uint8_t { SEARCH_PASS_NONE, SEARCH_PASS_FIRST, SEARCH_PASS_CONFIRM };
  enum class SearchResult : uint8_t { SEARCH_RESULT_MORE, SEARCH_RESULT_DONE, SEARCH_RESULT_FAILED };

  static constexpr uint32_t SEARCH_AGAIN_INTERVAL_MS = 30000;

  bool reserved_{false};

  std::vector<uint64_t> devices_;
  RateLimiter<SEARCH_AGAIN_INTERVAL_MS> search_again_limit_;
  // State of search_again(). An index is below 255, so all counts fit.
  SearchPass search_pass_{SearchPass::SEARCH_PASS_NONE};
  uint8_t expected_count_{0};
  uint8_t known_count_{0};       ///< Devices before the search
  uint8_t first_pass_count_{0};  ///< Devices after the first pass
  uint8_t search_position_{0};

  void start_search_pass_(SearchPass pass);
  void schedule_search_step_();
  void search_step_();
  /// Read one device, and add it to the list if it is behind the known ones.
  SearchResult search_next_device_();

  /// Check the CRC of an address from the search, and log a bad one.
  static bool check_address_crc(uint64_t address);

  /// log the found devices
  void dump_devices_(const char *tag);

  /** Reset the bus, should be done before all write operations.
   *
   * Takes approximately 1ms.
   *
   * @return Whether the operation was successful.
   */
  bool reset_();

  /**
   * Bus Reset
   * @return -1: signal fail, 0: no device detected, 1: device detected
   */
  virtual int reset_int() = 0;

  /// Reset the device search.
  virtual void reset_search() = 0;

  /// Search for a 1-Wire device on the bus. Returns 0 if all devices have been found.
  virtual uint64_t search_int() = 0;
};

}  // namespace esphome::one_wire
