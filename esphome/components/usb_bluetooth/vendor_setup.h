#pragma once

#include <cstddef>
#include <cstdint>

#include "hci.h"

namespace esphome::usb_bluetooth {

/// What a VendorSetup sends its HCI commands through.
class HciCommandSender {
 public:
  /// Send a command with at most 255 bytes of parameters. When it succeeds, its return
  /// parameters go to VendorSetup::on_command_complete(); when it fails, so does the start-up.
  virtual void send_vendor_command(uint16_t opcode, const uint8_t *params, size_t len) = 0;

 protected:
  ~HciCommandSender() = default;
};

/// Vendor specific setup of a controller, such as a firmware download, between its reset and
/// the reading of its address. It runs in the main loop, one command at a time.
class VendorSetup {
 public:
  enum class Result : uint8_t {
    RESULT_PENDING,  // a command was sent
    RESULT_DONE,     // the controller was changed: its version is read again
    RESULT_SKIPPED,  // nothing was done to this controller
    RESULT_FAILED,   // the controller cannot be used
  };

  /// A controller was reset and reported this version. Starts over, whatever happened before.
  virtual Result start(HciCommandSender &sender, const HciVersion &version) = 0;
  /// The return parameters, after the status, of the command sent last.
  virtual Result on_command_complete(HciCommandSender &sender, const uint8_t *params, size_t len) = 0;
  /// The version the controller reports after RESULT_DONE.
  virtual void on_version_changed(const HciVersion &version) {}
  virtual void dump_config() {}

 protected:
  ~VendorSetup() = default;
};

}  // namespace esphome::usb_bluetooth
