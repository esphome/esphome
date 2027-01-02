#pragma once

#include "one_wire_bus.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome::one_wire {

#define LOG_ONE_WIRE_DEVICE(this) \
  do { \
    char address_buf[format_hex_prefixed_size(sizeof(uint64_t))]; \
    ESP_LOGCONFIG(TAG, "  Address: %s (%s)", format_hex_prefixed_to(address_buf, (this)->address_), \
                  LOG_STR_ARG((this)->bus_->get_model_str((this)->address_ & 0xff))); \
  } while (0)

class OneWireDevice {
 public:
  /// @brief store the address of the device
  /// @param address of the device
  void set_address(uint64_t address) { this->address_ = address; }

  void set_index(uint8_t index) { this->index_ = index; }

  /// @brief store the pointer to the OneWireBus to use
  /// @param bus pointer to the OneWireBus object
  void set_one_wire_bus(OneWireBus *bus) { this->bus_ = bus; }

 protected:
  static constexpr uint8_t INDEX_NOT_SET = 255;

  uint64_t address_{0};
  uint8_t index_{INDEX_NOT_SET};
  bool ambiguous_reported_{false};
  OneWireBus *bus_{nullptr};  ///< pointer to OneWireBus instance

  /// @brief find an address if necessary
  /// should be called from setup
  /// @param find_late the driver calls find_late_address_() if this fails
  bool check_address_or_index_(bool find_late = false);

  /// @brief find an address after boot, for a device that was missing in setup
  /// Needs check_address_or_index_(true) in setup. Call it on each update while the address is 0. It starts a search in
  /// the background at a limited rate, so a device that is found gets its address on a later call.
  bool find_late_address_();

  /// @brief send command on the bus
  /// @param cmd command to send
  bool send_command_(uint8_t cmd);

  /// @brief take the address from the devices found so far, without logging a failure
  bool select_address_();

  /// @brief log once that there are several devices and no index
  void report_ambiguous_();
};

}  // namespace esphome::one_wire
