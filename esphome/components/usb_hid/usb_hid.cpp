#include "usb_hid.h"

#if defined(USE_ESP32_VARIANT_ESP32P4) || defined(USE_ESP32_VARIANT_ESP32S2) || defined(USE_ESP32_VARIANT_ESP32S3) || \
    defined(USE_ESP32_VARIANT_ESP32S31) || defined(USE_ESP32_VARIANT_ESP32H4)

#include <algorithm>
#include <span>

#include "esphome/core/application.h"
#include "esphome/core/log.h"

namespace esphome::usb_hid {

ESPHOME_LOG_TAG(TAG, "usb_hid");

static constexpr uint32_t TASK_STACK_SIZE = 4096;
static constexpr UBaseType_t WORKER_TASK_PRIORITY = 4;
static constexpr UBaseType_t REQUEST_QUEUE_SIZE = 16;
/// How long the main loop keeps running without a pause after a report. The driver reads one report per loop.
static constexpr uint32_t FAST_LOOP_MS = 1000;
static constexpr uint32_t RESTART_DELAY_MS = 500;

// Key codes of the HID usage page "Keyboard"
static constexpr uint8_t KEY_A = 0x04;
static constexpr uint8_t KEY_1 = 0x1E;
static constexpr uint8_t KEY_ENTER = 0x28;
static constexpr uint8_t KEY_KEYPAD_SLASH = 0x54;
static constexpr uint8_t KEY_LEFT_CONTROL = 0xE0;
static constexpr uint8_t MODIFIERS_SHIFT = 0x22;
static constexpr uint8_t MODIFIERS_NO_CHARACTER = 0xDD;  // Control, Alt and GUI
static constexpr size_t FIRST_KEY = 2;

// US layout, from KEY_1, KEY_ENTER and KEY_KEYPAD_SLASH
static constexpr char DIGITS_SHIFTED[] = "!@#$%^&*()";
static constexpr char SYMBOLS[] = "\r\x1B\b\t -=[]\\\\;'`,./";
static constexpr char SYMBOLS_SHIFTED[] = "\r\x1B\b\t _+{}||:\"~<>?";
static constexpr char KEYPAD[] = "/*-+\r1234567890.";

/// The ASCII character of a key on a US keyboard, 0 when it has none
static uint8_t key_to_ascii(uint8_t key, uint8_t modifiers) {
  if ((modifiers & MODIFIERS_NO_CHARACTER) != 0)
    return 0;
  const bool shift = (modifiers & MODIFIERS_SHIFT) != 0;
  if (key >= KEY_A && key < KEY_1)
    return (shift ? 'A' : 'a') + (key - KEY_A);
  if (key >= KEY_1 && key < KEY_ENTER) {
    const uint8_t index = key - KEY_1;
    return shift ? DIGITS_SHIFTED[index] : '0' + (index + 1) % 10;
  }
  if (key >= KEY_ENTER && key < KEY_ENTER + sizeof(SYMBOLS) - 1)
    return (shift ? SYMBOLS_SHIFTED : SYMBOLS)[key - KEY_ENTER];
  if (key >= KEY_KEYPAD_SLASH && key < KEY_KEYPAD_SLASH + sizeof(KEYPAD) - 1)
    return KEYPAD[key - KEY_KEYPAD_SLASH];
  return 0;
}

static const LogString *protocol_name(hid_protocol_t protocol) {
  return protocol == HID_PROTOCOL_KEYBOARD ? LOG_STR("Keyboard") : LOG_STR("Mouse");
}

void USBHID::setup() {
  for (auto &interface : this->interfaces_)
    interface.parent = this;
  this->requests_ = xQueueCreate(REQUEST_QUEUE_SIZE, sizeof(HIDRequest));
  if (this->requests_ == nullptr) {
    this->mark_failed(LOG_STR("Failed to create the queue"));
    return;
  }
  // The requests that set a device up wait for an answer that the main loop handles, and they can take seconds
  if (!this->worker_.create(&USBHID::worker_task, "usb_hid", TASK_STACK_SIZE, this, WORKER_TASK_PRIORITY, false)) {
    this->mark_failed(LOG_STR("Failed to create the worker task"));
    return;
  }
  hid_host_driver_config_t config{};
  // The main loop also runs the USB host library. Handling the events of the driver there too means that no device can
  // disappear while the driver handles the disconnect of another one: with a task of its own, the driver then frees a
  // transfer that is still in use.
  config.create_background_task = false;
  config.callback = &USBHID::driver_event_cb;
  config.callback_arg = this;
  esp_err_t err = hid_host_install(&config);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "hid_host_install failed: %s", esp_err_to_name(err));
    this->mark_failed(LOG_STR("Failed to install the HID driver"));
  }
}

void USBHID::dump_config() {
  ESP_LOGCONFIG(TAG, "USB HID:");
  for (const auto &interface : this->interfaces_) {
    if (interface.in_use.load()) {
      ESP_LOGCONFIG(TAG, "  %s connected", LOG_STR_ARG(protocol_name(interface.protocol)));
    }
  }
}

// Main loop
void USBHID::driver_event_cb(hid_host_device_handle_t handle, hid_host_driver_event_t event, void *arg) {
  if (event != HID_HOST_DRIVER_EVENT_CONNECTED)
    return;
  const HIDRequest request{.handle = handle, .interface = nullptr};
  if (xQueueSend(static_cast<USBHID *>(arg)->requests_, &request, 0) != pdTRUE) {
    ESP_LOGW(TAG, "Too many devices at once, one is ignored");
  }
}

// Main loop
void USBHID::interface_event_cb(hid_host_device_handle_t handle, hid_host_interface_event_t event, void *arg) {
  auto *interface = static_cast<HIDInterface *>(arg);
  USBHID *self = interface->parent;
  switch (event) {
    case HID_HOST_INTERFACE_EVENT_INPUT_REPORT: {
      std::array<uint8_t, REPORT_SIZE> report{};
      size_t length = 0;
      if (hid_host_device_get_raw_input_report_data(handle, report.data(), report.size(), &length) == ESP_OK &&
          length > 0) {
        self->last_report_ = App.get_loop_component_start_time();
        self->high_freq_.start();
        self->handle_report_(*interface, report);
      }
      break;
    }
    case HID_HOST_INTERFACE_EVENT_TRANSFER_ERROR: {
      // The driver stops reading after an error
      const HIDRequest request{.handle = handle, .interface = interface};
      if (xQueueSend(self->requests_, &request, 0) != pdTRUE) {
        ESP_LOGW(TAG, "Restart after a read error was dropped");
      }
      break;
    }
    case HID_HOST_INTERFACE_EVENT_DISCONNECTED:
      self->disconnected_(*interface);
      break;
    default:
      break;
  }
}

void USBHID::disconnected_(HIDInterface &interface) {
  // The driver frees the device after this. Its transfers have ended, so a request of the worker ends at once.
  while (interface.busy.load())
    vTaskDelay(1);
  // Frees the interface in the driver
  hid_host_device_close(interface.handle);
  // An empty report releases what is still pressed
  this->handle_report_(interface, {});
  ESP_LOGI(TAG, "%s disconnected", LOG_STR_ARG(protocol_name(interface.protocol)));
  interface.failed.store(false);
  interface.in_use.store(false);
}

void USBHID::worker_task(void *param) {
  auto *self = static_cast<USBHID *>(param);
  HIDRequest request;
  while (true) {
    if (xQueueReceive(self->requests_, &request, portMAX_DELAY) != pdTRUE)
      continue;
    if (request.interface == nullptr) {
      self->open_(request.handle);
    } else {
      self->restart_(*request.interface);
    }
  }
}

// Worker task
void USBHID::open_(hid_host_device_handle_t handle) {
  HIDInterface *interface;
  hid_host_dev_info_t info{};
  {
    // The device stays while this is held
    LockGuard lock(this->driver_mutex_);
    hid_host_dev_params_t params;
    if (hid_host_device_get_params(handle, &params) != ESP_OK || hid_host_get_device_info(handle, &info) != ESP_OK)
      return;  // Gone already
    const auto protocol = static_cast<hid_protocol_t>(params.proto);
    if (params.sub_class != HID_SUBCLASS_BOOT_INTERFACE ||
        (protocol != HID_PROTOCOL_KEYBOARD && protocol != HID_PROTOCOL_MOUSE)) {
      ESP_LOGD(TAG, "Interface %u of %04X:%04X is not a boot keyboard or mouse", params.iface_num, info.VID, info.PID);
      return;
    }
    interface = std::find_if(this->interfaces_.begin(), this->interfaces_.end(),
                             [](const HIDInterface &other) { return !other.in_use.load(); });
    if (interface == this->interfaces_.end()) {
      ESP_LOGW(TAG, "%04X:%04X ignored: at most %u keyboards and mice", info.VID, info.PID,
               static_cast<unsigned>(MAX_INTERFACES));
      return;
    }
    const hid_host_device_config_t config{.callback = &USBHID::interface_event_cb, .callback_arg = interface};
    const esp_err_t err = hid_host_device_open(handle, &config);
    if (err != ESP_OK) {
      ESP_LOGW(TAG, "Opening %04X:%04X failed: %s", info.VID, info.PID, esp_err_to_name(err));
      return;
    }
    interface->handle = handle;
    interface->protocol = protocol;
    interface->busy.store(true);
    interface->in_use.store(true);
  }
  const esp_err_t err = start_(*interface);
  if (err == ESP_OK) {
    ESP_LOGI(TAG, "%s %04X:%04X connected", LOG_STR_ARG(protocol_name(interface->protocol)), info.VID, info.PID);
  } else {
    ESP_LOGW(TAG, "Setting up %04X:%04X failed: %s", info.VID, info.PID, esp_err_to_name(err));
    interface->failed.store(true);
  }
  // The main loop can free the interface from here on
  interface->busy.store(false);
}

// Worker task
esp_err_t USBHID::start_(const HIDInterface &interface) {
  esp_err_t err = hid_class_request_set_protocol(interface.handle, HID_REPORT_PROTOCOL_BOOT);
  if (err != ESP_OK)
    return err;
  // Some devices accept the request and keep sending reports of their own format, which would read as random keys
  hid_report_protocol_t protocol = HID_REPORT_PROTOCOL_BOOT;
  if (hid_class_request_get_protocol(interface.handle, &protocol) == ESP_OK && protocol != HID_REPORT_PROTOCOL_BOOT) {
    ESP_LOGW(TAG, "The device does not switch to the boot protocol");
    return ESP_ERR_NOT_SUPPORTED;
  }
  // Report changes only; optional for a device, so an error does not matter
  if (interface.protocol == HID_PROTOCOL_KEYBOARD)
    hid_class_request_set_idle(interface.handle, 0, 0);
  return hid_host_device_start(interface.handle);
}

// Worker task
void USBHID::restart_(HIDInterface &interface) {
  // A device that is being unplugged also fails to read; give the driver time to notice
  vTaskDelay(pdMS_TO_TICKS(RESTART_DELAY_MS));
  // Halting and starting the endpoint does not wait for the device, so the main loop can wait for this
  LockGuard lock(this->driver_mutex_);
  if (!interface.in_use.load())
    return;
  esp_err_t err = hid_host_device_stop(interface.handle);
  if (err == ESP_OK)
    err = hid_host_device_start(interface.handle);
  if (err == ESP_OK) {
    ESP_LOGW(TAG, "%s: reading again after an error", LOG_STR_ARG(protocol_name(interface.protocol)));
  } else {
    ESP_LOGW(TAG, "%s: restart failed: %s", LOG_STR_ARG(protocol_name(interface.protocol)), esp_err_to_name(err));
  }
}

void USBHID::loop() {
  {
    LockGuard lock(this->driver_mutex_);
    hid_host_handle_events(0);
    for (auto &interface : this->interfaces_) {
      // Reported as a disconnect, which frees the interface
      if (interface.failed.exchange(false))
        hid_host_device_close(interface.handle);
    }
  }
  this->flush_motion_();
  if (App.get_loop_component_start_time() - this->last_report_ > FAST_LOOP_MS)
    this->high_freq_.stop();
}

void USBHID::handle_report_(HIDInterface &interface, const std::array<uint8_t, REPORT_SIZE> &report) {
  if (interface.protocol == HID_PROTOCOL_KEYBOARD) {
    // Too many keys at once: every key code is an error code from 1 to 3
    if (report[FIRST_KEY] > 0 && report[FIRST_KEY] < KEY_A)
      return;
    const auto last = interface.report;
    interface.report = report;
    this->handle_keyboard_(last, report);
  } else {
    const auto last = interface.report;
    interface.report = report;
    this->handle_mouse_(last, report);
  }
}

void USBHID::handle_keyboard_(const std::array<uint8_t, REPORT_SIZE> &last,
                              const std::array<uint8_t, REPORT_SIZE> &report) {
  const uint8_t modifiers = report[0];
  const auto last_keys = std::span(last).subspan<FIRST_KEY>();
  const auto keys = std::span(report).subspan<FIRST_KEY>();
  for (uint8_t key : last_keys) {
    if (key != 0 && std::find(keys.begin(), keys.end(), key) == keys.end())
      this->key_changed_(key, modifiers, false);
  }
  const uint8_t changed = last[0] ^ modifiers;
  for (uint8_t bit = 0; bit < 8; bit++) {
    if ((changed & (1U << bit)) != 0)
      this->key_changed_(KEY_LEFT_CONTROL + bit, modifiers, (modifiers & (1U << bit)) != 0);
  }
  for (uint8_t key : keys) {
    if (key != 0 && std::find(last_keys.begin(), last_keys.end(), key) == last_keys.end())
      this->key_changed_(key, modifiers, true);
  }
}

void USBHID::key_changed_(uint8_t key, uint8_t modifiers, bool pressed) {
  ESP_LOGV(TAG, "Key 0x%02X %s, modifiers 0x%02X", key,
           pressed ? LOG_STR_LITERAL("pressed") : LOG_STR_LITERAL("released"), modifiers);
  if (!pressed) {
#ifdef USB_HID_ON_KEY_RELEASE_COUNT
    this->key_release_.trigger(key, modifiers);
#endif
    return;
  }
#ifdef USB_HID_ON_KEY_PRESS_COUNT
  this->key_press_.trigger(key, modifiers);
#endif
  const uint8_t character = key_to_ascii(key, modifiers);
  if (character != 0)
    this->send_key_(character);
}

void USBHID::handle_mouse_(const std::array<uint8_t, REPORT_SIZE> &last,
                           const std::array<uint8_t, REPORT_SIZE> &report) {
  const uint8_t changed = last[0] ^ report[0];
  // A button acts where the pointer was before this report
  if (changed != 0)
    this->flush_motion_();
  for (uint8_t bit = 0; bit < 8; bit++) {
    if ((changed & (1U << bit)) == 0)
      continue;
    const uint8_t button = bit + 1;
    const bool pressed = (report[0] & (1U << bit)) != 0;
    ESP_LOGV(TAG, "Mouse button %u %s", button, pressed ? LOG_STR_LITERAL("pressed") : LOG_STR_LITERAL("released"));
    if (pressed) {
#ifdef USB_HID_ON_MOUSE_BUTTON_PRESS_COUNT
      this->button_press_.trigger(button);
#endif
    } else {
#ifdef USB_HID_ON_MOUSE_BUTTON_RELEASE_COUNT
      this->button_release_.trigger(button);
#endif
    }
  }
  this->motion_x_ += static_cast<int8_t>(report[1]);
  this->motion_y_ += static_cast<int8_t>(report[2]);
  // Not part of the boot protocol, but mice with a wheel send it here
  this->motion_wheel_ += static_cast<int8_t>(report[3]);
}

void USBHID::flush_motion_() {
  if (this->motion_x_ != 0 || this->motion_y_ != 0) {
    ESP_LOGVV(TAG, "Mouse moved %d, %d", this->motion_x_, this->motion_y_);
#ifdef USB_HID_ON_MOUSE_MOVE_COUNT
    this->mouse_move_.trigger(this->motion_x_, this->motion_y_);
#endif
    this->motion_x_ = 0;
    this->motion_y_ = 0;
  }
  if (this->motion_wheel_ != 0) {
    ESP_LOGV(TAG, "Mouse wheel %d", this->motion_wheel_);
#ifdef USB_HID_ON_MOUSE_WHEEL_COUNT
    this->mouse_wheel_.trigger(this->motion_wheel_);
#endif
    this->motion_wheel_ = 0;
  }
}

}  // namespace esphome::usb_hid

#endif
