#pragma once

#include "esphome/core/defines.h"

#if defined(USE_ESP32_VARIANT_ESP32P4) || defined(USE_ESP32_VARIANT_ESP32S2) || defined(USE_ESP32_VARIANT_ESP32S3) || \
    defined(USE_ESP32_VARIANT_ESP32S31) || defined(USE_ESP32_VARIANT_ESP32H4)

#include <array>
#include <atomic>
#include <initializer_list>

#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>

#include "esphome/components/usb_host/usb_host.h"
#include "esphome/core/automation.h"
#include "esphome/core/helpers.h"
#include "gamepad.h"

namespace esphome::usb_gamepad {

enum class ControllerType : uint8_t {
  CONTROLLER_TYPE_NONE,
  CONTROLLER_TYPE_XBOX_360,
  CONTROLLER_TYPE_XBOX_ONE,
  CONTROLLER_TYPE_DUALSHOCK_4,
};

/// Every report of a controller is an interrupt packet of a full speed device
static constexpr size_t REPORT_SIZE = 64;

struct Report {
  std::array<uint8_t, REPORT_SIZE> data;
  uint8_t length;
};

/// A transfer the component owns. The USB task has it while it is in flight, the main loop otherwise.
enum class TransferPhase : uint8_t {
  TRANSFER_PHASE_IDLE,
  TRANSFER_PHASE_IN_FLIGHT,
  /// Finished, and the main loop has not looked at the result yet
  TRANSFER_PHASE_DONE,
};

struct Transfer {
  usb_transfer_t *transfer{nullptr};
  std::atomic<TransferPhase> phase{TransferPhase::TRANSFER_PHASE_IDLE};

  bool in_flight() const {
    return this->phase.load(std::memory_order_acquire) == TransferPhase::TRANSFER_PHASE_IN_FLIGHT;
  }
  /// True once for each transfer that finished
  bool take_done() {
    if (this->phase.load(std::memory_order_acquire) != TransferPhase::TRANSFER_PHASE_DONE)
      return false;
    this->phase.store(TransferPhase::TRANSFER_PHASE_IDLE);
    return true;
  }
  bool succeeded() const { return this->transfer->status == USB_TRANSFER_STATUS_COMPLETED; }
};

/// What the control transfer is used for
enum class ControlRequest : uint8_t {
  CONTROL_REQUEST_START,
  CONTROL_REQUEST_CLEAR_OUT,
  CONTROL_REQUEST_CLEAR_IN,
};

/// A wired game controller: those that use a protocol of the Xbox, and the DualShock 4.
class USBGamepad final : public usb_host::USBClient {
 public:
  USBGamepad(uint16_t vid, uint16_t pid) : usb_host::USBClient(vid, pid) {}

  void setup() override;
  void loop() override;
  void dump_config() override;

  /// The sticks, triggers and buttons as last reported, for use in lambdas
  const GamepadState &get_state() const { return this->gamepad_state_; }
  bool is_pressed(Button button) const {
    return (this->gamepad_state_.buttons & (1U << static_cast<uint8_t>(button))) != 0;
  }

#ifdef USB_GAMEPAD_ON_BUTTON_PRESS_COUNT
  void add_on_button_press_automation(Automation<Button> *automation) { this->button_press_.add(automation); }
#endif
#ifdef USB_GAMEPAD_ON_BUTTON_RELEASE_COUNT
  void add_on_button_release_automation(Automation<Button> *automation) { this->button_release_.add(automation); }
#endif
#ifdef USB_GAMEPAD_ON_AXIS_COUNT
  void add_on_axis_automation(Automation<Axis, int> *automation) { this->axis_.add(automation); }
#endif

 protected:
  void on_connected() override;
  /// Closes the device once no transfer is in flight, which can be in a later loop
  void disconnect() override;
  void on_disconnected() override;

  bool find_interface_();
  void close_();
  bool allocate_(Transfer &transfer, size_t size);
  void start_controller_();
  bool send_start_step_();
  void start_step_done_(bool success);
  bool submit_control_(ControlRequest request, uint8_t type, uint8_t code, uint16_t value, uint16_t index,
                       uint16_t length = 0);
  void handle_control_done_();
  void handle_send_done_();
  static void transfer_done(usb_transfer_t *transfer);
  static void read_done(usb_transfer_t *transfer);
  void read_();
  void stop_endpoint_(uint8_t endpoint);
  void schedule_restart_read_();
  void restart_read_();
  bool clear_halt_(ControlRequest request, uint8_t endpoint);
  void claim_again_();
  void release_controls_();
  void clear_warning_();
  bool send_(const uint8_t *packet, size_t length);
  bool send_(std::initializer_list<uint8_t> packet) { return this->send_(packet.begin(), packet.size()); }
  bool send_gip_(std::initializer_list<uint8_t> packet);
  void handle_report_(const Report &report);
  void update_buttons_(uint16_t buttons);
  void update_axes_(const std::array<int16_t, AXIS_COUNT> &axes);

  /// From the USB task to the main loop
  QueueHandle_t reports_{nullptr};
  // Not from the pool of the USB client: each is reused without the heap, and disconnect() knows what is in flight
  Transfer read_transfer_;
  Transfer send_transfer_;
  Transfer control_transfer_;
  GamepadState gamepad_state_{};
  /// The axes the automations were last told about
  std::array<int16_t, AXIS_COUNT> reported_axes_{};
  uint16_t report_descriptor_size_{0};
  ControllerType type_{ControllerType::CONTROLLER_TYPE_NONE};
  uint8_t interface_number_{0};
  uint8_t in_endpoint_{0};
  uint8_t out_endpoint_{0};
  uint8_t in_packet_size_{0};
  uint8_t sequence_{0};
  uint8_t failed_reads_{0};
  /// The step that starts the controller, and how often in a row it failed
  uint8_t start_step_{0};
  uint8_t start_failures_{0};
  ControlRequest control_request_{ControlRequest::CONTROL_REQUEST_START};
  /// The packet being sent is a start step
  bool sending_start_{false};
  bool claimed_{false};
  bool closing_{false};
  std::atomic<bool> reading_{false};
  RateLimiter<60000> read_error_log_;

#ifdef USB_GAMEPAD_ON_BUTTON_PRESS_COUNT
  AutomationList<USB_GAMEPAD_ON_BUTTON_PRESS_COUNT, Button> button_press_;
#endif
#ifdef USB_GAMEPAD_ON_BUTTON_RELEASE_COUNT
  AutomationList<USB_GAMEPAD_ON_BUTTON_RELEASE_COUNT, Button> button_release_;
#endif
#ifdef USB_GAMEPAD_ON_AXIS_COUNT
  AutomationList<USB_GAMEPAD_ON_AXIS_COUNT, Axis, int> axis_;
#endif
};

}  // namespace esphome::usb_gamepad

#endif
