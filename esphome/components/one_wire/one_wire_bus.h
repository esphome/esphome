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

  /// Read an 64-bit unsigned integer from the bus.
  virtual uint64_t read64() = 0;

  /// Select a specific address on the bus for the following command.
  bool select(uint64_t address);

  /// Return the list of found devices.
  const std::vector<uint64_t> &get_devices();

  /// Search for 1-Wire devices on the bus.
  void search();

  /// Make room for \p count devices, so search_again() does not allocate. Call it from setup() only.
  void reserve_devices(size_t count) { this->devices_.reserve(count); }

  /// Look for devices that did not answer the search at boot. The limit of one search every 30 s is shared by all
  /// devices on the bus, because a search blocks the main loop.
  ///
  /// New devices are only added behind the known ones, and only if those still answer in the same order. So an
  /// index never changes its device. Otherwise the list stays as it is.
  /// @param now App.get_loop_component_start_time()
  void search_again(uint32_t now);

  /// Get the description string for this model.
  const LogString *get_model_str(uint8_t model);

 protected:
  static constexpr uint32_t SEARCH_AGAIN_INTERVAL_MS = 30000;

  std::vector<uint64_t> devices_;
  RateLimiter<SEARCH_AGAIN_INTERVAL_MS> search_again_limit_;

  /// Add the devices behind the known ones to the list, up to its capacity.
  /// Returns false if the search failed or the known devices did not answer in the same order. The caller then removes
  /// what was added.
  bool search_new_devices_();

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
