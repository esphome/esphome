#pragma once

#include "esphome/core/defines.h"

#if defined(USE_ESP32_VARIANT_ESP32P4) || defined(USE_ESP32_VARIANT_ESP32S2) || defined(USE_ESP32_VARIANT_ESP32S3) || \
    defined(USE_ESP32_VARIANT_ESP32S31) || defined(USE_ESP32_VARIANT_ESP32H4)

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>

#include "esphome/components/key_provider/key_provider.h"
#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/core/static_task.h"

#include "boot_protocol.h"
#include "usb/hid_host.h"

namespace esphome::usb_hid {

/// A combo receiver takes one for its keyboard and one for its mouse.
static constexpr size_t MAX_INTERFACES = 8;

class USBHID;

/// A keyboard or mouse interface in use. The worker task takes a free one, the main loop frees it.
struct HIDInterface {
  USBHID *parent{nullptr};
  hid_host_device_handle_t handle{nullptr};
  std::atomic<bool> in_use{false};
  /// Counts the devices that used this place, so that a late request does not reach the next one
  uint32_t connection{0};
  /// The device is gone, so the worker must stop
  std::atomic<bool> gone{false};
  /// The worker makes requests to the device, so the driver must not free it
  std::atomic<bool> busy{false};
  /// The worker could not set the device up
  std::atomic<bool> failed{false};
  hid_protocol_t protocol{HID_PROTOCOL_NONE};
  /// Read errors since the last report
  std::atomic<uint8_t> read_errors{0};
  // Main loop only
  bool format_warned{false};
  bool restart_needed{false};
  Report report{};  ///< The last one
};

enum class HIDRequestType : uint8_t {
  HID_REQUEST_TYPE_OPEN,
  HID_REQUEST_TYPE_RESTART,  ///< Start again after a read error
  HID_REQUEST_TYPE_LEDS,
};

struct HIDRequest {
  hid_host_device_handle_t handle;
  /// nullptr for a new one
  HIDInterface *interface;
  uint32_t connection;
  HIDRequestType type;
};

/// Keyboards and mice on the USB host port, read with the HID boot protocol.
class USBHID final : public Component, public key_provider::KeyProvider {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;
  // After usb_host has installed the USB Host Library
  float get_setup_priority() const override { return setup_priority::BUS - 1.0f; }

#ifdef USB_HID_ON_KEY_PRESS_COUNT
  void add_on_key_press_automation(Automation<uint8_t, uint8_t> *automation) { this->key_press_.add(automation); }
#endif
#ifdef USB_HID_ON_KEY_RELEASE_COUNT
  void add_on_key_release_automation(Automation<uint8_t, uint8_t> *automation) { this->key_release_.add(automation); }
#endif
#ifdef USB_HID_ON_MOUSE_MOVE_COUNT
  void add_on_mouse_move_automation(Automation<int, int> *automation) { this->mouse_move_.add(automation); }
#endif
#ifdef USB_HID_ON_MOUSE_WHEEL_COUNT
  void add_on_mouse_wheel_automation(Automation<int> *automation) { this->mouse_wheel_.add(automation); }
#endif
#ifdef USB_HID_ON_MOUSE_BUTTON_PRESS_COUNT
  void add_on_mouse_button_press_automation(Automation<uint8_t> *automation) { this->button_press_.add(automation); }
#endif
#ifdef USB_HID_ON_MOUSE_BUTTON_RELEASE_COUNT
  void add_on_mouse_button_release_automation(Automation<uint8_t> *automation) {
    this->button_release_.add(automation);
  }
#endif

 protected:
  static void driver_event_cb(hid_host_device_handle_t handle, hid_host_driver_event_t event, void *arg);
  static void interface_event_cb(hid_host_device_handle_t handle, hid_host_interface_event_t event, void *arg);
  static void worker_task(void *param);

  void open_(hid_host_device_handle_t handle);
  /// Set the device up for the boot protocol and start reading
  esp_err_t start_reading_(const HIDInterface &interface);
  void restart_(HIDInterface &interface, uint32_t connection);
  void set_leds_(HIDInterface &interface, uint32_t connection);
  void write_leds_(const HIDInterface &interface);
  bool queue_request_(HIDRequestType type, HIDInterface &interface);
  void disconnected_(HIDInterface &interface);

  void handle_report_(HIDInterface &interface, const Report &report);
  void toggle_lock_(uint8_t lock);
  void handle_mouse_(const Report &last, const Report &report);
  void key_changed_(uint8_t key, uint8_t modifiers, bool pressed);
  void flush_motion_();
  void keep_loop_fast_();

  StaticTask worker_;
  std::array<HIDInterface, MAX_INTERFACES> interfaces_{};
  /// From the main loop to the worker task
  QueueHandle_t requests_{nullptr};
  /// Held while the driver handles events, which can free a device
  Mutex driver_mutex_;
  HighFrequencyLoopRequester high_freq_;
  /// LOCK_NUM and LOCK_CAPS, shared by all keyboards. Set by the main loop.
  std::atomic<uint8_t> locks_{LOCK_NUM};
  uint32_t last_activity_{0};
  /// Mouse motion of the reports handled in this loop
  int motion_x_{0};
  int motion_y_{0};
  int motion_wheel_{0};

#ifdef USB_HID_ON_KEY_PRESS_COUNT
  AutomationList<USB_HID_ON_KEY_PRESS_COUNT, uint8_t, uint8_t> key_press_;
#endif
#ifdef USB_HID_ON_KEY_RELEASE_COUNT
  AutomationList<USB_HID_ON_KEY_RELEASE_COUNT, uint8_t, uint8_t> key_release_;
#endif
#ifdef USB_HID_ON_MOUSE_MOVE_COUNT
  AutomationList<USB_HID_ON_MOUSE_MOVE_COUNT, int, int> mouse_move_;
#endif
#ifdef USB_HID_ON_MOUSE_WHEEL_COUNT
  AutomationList<USB_HID_ON_MOUSE_WHEEL_COUNT, int> mouse_wheel_;
#endif
#ifdef USB_HID_ON_MOUSE_BUTTON_PRESS_COUNT
  AutomationList<USB_HID_ON_MOUSE_BUTTON_PRESS_COUNT, uint8_t> button_press_;
#endif
#ifdef USB_HID_ON_MOUSE_BUTTON_RELEASE_COUNT
  AutomationList<USB_HID_ON_MOUSE_BUTTON_RELEASE_COUNT, uint8_t> button_release_;
#endif
};

}  // namespace esphome::usb_hid

#endif
