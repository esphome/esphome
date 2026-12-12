#pragma once

#if defined(USE_ESP32_VARIANT_ESP32P4) || defined(USE_ESP32_VARIANT_ESP32S2) || defined(USE_ESP32_VARIANT_ESP32S3) || \
    defined(USE_ESP32_VARIANT_ESP32S31) || defined(USE_ESP32_VARIANT_ESP32H4)

#include "esphome/components/usb_host/usb_host.h"
#include "esphome/core/component.h"
#include "hci.h"
#include "vendor_setup.h"

#include <atomic>
#include <cstdint>
#include <vector>

namespace esphome::usb_bluetooth {

/// A USB Bluetooth dongle (Bluetooth Core Specification, USB transport) as a usb_host client.
///
/// HCI commands are class requests on endpoint 0 and events arrive on the interrupt IN endpoint
/// of the controller interface (class E0, subclass 01, protocol 01). On connect the controller is
/// reset, a configured VendorSetup runs, and the version, address and name are read and logged, as
/// are the dongle's USB IDs and names; dump_config() shows them again.
class USBBluetooth final : public usb_host::USBClient, public HciCommandSender {
 public:
  using usb_host::USBClient::USBClient;

  void setup() override;
  void loop() override;
  void dump_config() override;

  /// Set before setup(); the object must outlive this one.
  void set_vendor_setup(VendorSetup *vendor_setup) { this->vendor_setup_ = vendor_setup; }

  /// Whether a controller is connected and answered the start-up commands.
  bool is_controller_ready() const { return this->step_ == ProbeStep::PROBE_STEP_READY; }
  /// The controller's public address, most significant byte first; all zero until it is ready.
  const uint8_t *address() const { return this->address_; }

 protected:
  enum class ProbeStep : uint8_t {
    PROBE_STEP_IDLE,
    PROBE_STEP_RESET,
    PROBE_STEP_READ_VERSION,
    PROBE_STEP_VENDOR_SETUP,
    PROBE_STEP_READ_VERSION_AFTER_SETUP,
    PROBE_STEP_READ_ADDRESS,
    PROBE_STEP_READ_NAME,
    PROBE_STEP_READY,
    PROBE_STEP_FAILED,
  };

  void on_connected() override;
  void on_disconnected() override;
  // Closes the device once the interface is released; until then loop() calls it again
  void disconnect() override;
  bool reports_connection_itself() const override { return true; }

  enum class FindResult : uint8_t { FIND_RESULT_FOUND, FIND_RESULT_NONE, FIND_RESULT_ERROR };
  FindResult find_interface_();
  void decline_();
  // Main loop: open the next device that is plugged in and not yet looked at, after one was closed.
  void try_next_device_();
  // USB task (main loop for the first read). False when no transfer slot was free.
  bool read_event_(uint32_t generation);
  // Main loop: stop and release the interface; false while a transfer has not completed
  bool release_interface_();
  // Main loop.
  void send_command_(uint16_t opcode, const uint8_t *params = nullptr, size_t len = 0);
  void send_vendor_command(uint16_t opcode, const uint8_t *params, size_t len) override {
    this->send_command_(opcode, params, len);
  }
  // The controller takes a command and the last one has left endpoint 0. Without the second check, a
  // controller that answers before the control transfer completes lets commands pile up in transfer slots.
  bool command_submittable_() const {
    return this->command_allowed_.load(std::memory_order_acquire) &&
           this->commands_in_flight_.load(std::memory_order_acquire) == 0;
  }
  // Main loop: submit command_, or leave it queued while the controller takes no command
  void submit_command_();
  void handle_command_complete_(const uint8_t *ret, size_t len);
  void handle_vendor_result_(VendorSetup::Result result);
  void read_address_();
  // False, after failing the probe, when the return parameters are shorter than needed
  bool check_length_(size_t len, size_t needed);
  void finish_probe_(bool ok);

  VendorSetup *vendor_setup_{nullptr};
  // The HCI command being sent, reserved in setup() so sending allocates nothing
  std::vector<uint8_t> command_{};
  // Device addresses (0..127) already looked at and not to be opened again while they stay plugged in
  uint32_t declined_[4]{};

  // Bumped on connect and disconnect, so completions of an earlier device are dropped.
  std::atomic<uint32_t> generation_{0};
  // The USB task stores the answer to the pending command here and sets the flag;
  // the main loop handles it and clears the flag.
  std::atomic<bool> complete_ready_{false};
  // Set by the USB task when the event read stopped and could not be queued again.
  std::atomic<bool> events_stopped_{false};
  // Whether the controller takes a command, as its last event with that number said; USB task writes
  std::atomic<bool> command_allowed_{true};
  // Control transfers not yet completed; the host stack asserts on closing a device with one
  std::atomic<uint8_t> commands_in_flight_{0};
  uint8_t complete_[HCI_EVENT_MAX]{};
  size_t complete_len_{0};
  // Event reassembly, USB task only
  HciEventAssembler assembler_{};

  std::atomic<uint16_t> pending_opcode_{0};
  uint16_t evt_mps_{0};
  uint16_t manufacturer_{0};
  uint16_t hci_revision_{0};
  uint16_t lmp_subversion_{0};
  uint8_t address_[6]{};
  uint8_t hci_version_{0};
  uint8_t intf_{0xFF};
  uint8_t evt_ep_{0};
  ProbeStep step_{ProbeStep::PROBE_STEP_IDLE};
  // command_ waits until the controller takes a command; main loop only
  bool command_queued_{false};
  // disconnect() is waiting for the transfers to finish
  bool closing_{false};
};

}  // namespace esphome::usb_bluetooth

#endif
