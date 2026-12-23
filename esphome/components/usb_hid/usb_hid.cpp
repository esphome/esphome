#include "usb_hid.h"

#if defined(USE_ESP32_VARIANT_ESP32P4) || defined(USE_ESP32_VARIANT_ESP32S2) || defined(USE_ESP32_VARIANT_ESP32S3) || \
    defined(USE_ESP32_VARIANT_ESP32S31) || defined(USE_ESP32_VARIANT_ESP32H4)

#include <algorithm>
#include <span>

#include "esphome/core/log.h"

namespace esphome::usb_hid {

ESPHOME_LOG_TAG(TAG, "usb_hid");

static constexpr uint32_t TASK_STACK_SIZE = 4096;
static constexpr UBaseType_t DRIVER_TASK_PRIORITY = 5;
static constexpr UBaseType_t WORKER_TASK_PRIORITY = 4;
static constexpr UBaseType_t EVENT_QUEUE_SIZE = 32;
static constexpr UBaseType_t REQUEST_QUEUE_SIZE = 16;
/// While the driver waits for room, the devices hold their reports back
static constexpr uint32_t EVENT_QUEUE_WAIT_MS = 100;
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
  this->events_ = xQueueCreate(EVENT_QUEUE_SIZE, sizeof(HIDEvent));
  this->requests_ = xQueueCreate(REQUEST_QUEUE_SIZE, sizeof(HIDRequest));
  if (this->events_ == nullptr || this->requests_ == nullptr) {
    this->mark_failed(LOG_STR("Failed to create the queues"));
    return;
  }
  // The requests that set a device up wait for an answer that the driver task handles, so they cannot be made from a
  // driver callback, and they can take seconds, so not from the main loop either
  if (!this->worker_.create(&USBHID::worker_task, "usb_hid", TASK_STACK_SIZE, this, WORKER_TASK_PRIORITY, false)) {
    this->mark_failed(LOG_STR("Failed to create the worker task"));
    return;
  }
  hid_host_driver_config_t config{};
  config.create_background_task = true;
  config.task_priority = DRIVER_TASK_PRIORITY;
  config.stack_size = TASK_STACK_SIZE;
  config.core_id = 0;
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

// Driver task
void USBHID::driver_event_cb(hid_host_device_handle_t handle, hid_host_driver_event_t event, void *arg) {
  if (event != HID_HOST_DRIVER_EVENT_CONNECTED)
    return;
  const HIDRequest request{.handle = handle, .interface = nullptr};
  if (xQueueSend(static_cast<USBHID *>(arg)->requests_, &request, 0) != pdTRUE) {
    ESP_LOGW(TAG, "Too many devices at once, one is ignored");
  }
}

// Driver task
void USBHID::interface_event_cb(hid_host_device_handle_t handle, hid_host_interface_event_t event, void *arg) {
  auto *interface = static_cast<HIDInterface *>(arg);
  USBHID *self = interface->parent;
  switch (event) {
    case HID_HOST_INTERFACE_EVENT_INPUT_REPORT: {
      HIDEvent report{.interface = interface, .disconnected = false, .report = {}};
      size_t length = 0;
      if (hid_host_device_get_raw_input_report_data(handle, report.report.data(), report.report.size(), &length) ==
              ESP_OK &&
          length > 0)
        self->queue_event_(report);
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
      // Frees the interface in the driver
      hid_host_device_close(handle);
      self->queue_event_({.interface = interface, .disconnected = true, .report = {}});
      break;
    default:
      break;
  }
}

// Driver task
void USBHID::queue_event_(const HIDEvent &event) {
  // A lost disconnect would keep the interface in use for ever
  const TickType_t wait = event.disconnected ? portMAX_DELAY : pdMS_TO_TICKS(EVENT_QUEUE_WAIT_MS);
  if (xQueueSend(this->events_, &event, wait) != pdTRUE)
    this->events_lost_.store(true);
  this->enable_loop_soon_any_context();
}

void USBHID::worker_task(void *param) {
  auto *self = static_cast<USBHID *>(param);
  HIDRequest request;
  while (true) {
    if (xQueueReceive(self->requests_, &request, portMAX_DELAY) != pdTRUE)
      continue;
    if (request.interface == nullptr) {
      self->open_(request.handle);
    } else if (request.interface->in_use.load() && request.interface->handle == request.handle) {
      self->restart_(*request.interface);
    }
  }
}

// Worker task
void USBHID::open_(hid_host_device_handle_t handle) {
  hid_host_dev_params_t params;
  if (hid_host_device_get_params(handle, &params) != ESP_OK)
    return;  // Gone already
  hid_host_dev_info_t info{};
  hid_host_get_device_info(handle, &info);
  const auto protocol = static_cast<hid_protocol_t>(params.proto);
  if (params.sub_class != HID_SUBCLASS_BOOT_INTERFACE ||
      (protocol != HID_PROTOCOL_KEYBOARD && protocol != HID_PROTOCOL_MOUSE)) {
    ESP_LOGD(TAG, "Interface %u of %04X:%04X is not a boot keyboard or mouse", params.iface_num, info.VID, info.PID);
    return;
  }
  auto *interface = std::find_if(this->interfaces_.begin(), this->interfaces_.end(),
                                 [](const HIDInterface &other) { return !other.in_use.load(); });
  if (interface == this->interfaces_.end()) {
    ESP_LOGW(TAG, "%04X:%04X ignored: at most %u keyboards and mice", info.VID, info.PID,
             static_cast<unsigned>(MAX_INTERFACES));
    return;
  }
  interface->handle = handle;
  interface->protocol = protocol;
  interface->in_use.store(true);
  const hid_host_device_config_t config{.callback = &USBHID::interface_event_cb, .callback_arg = interface};
  esp_err_t err = hid_host_device_open(handle, &config);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "Opening %04X:%04X failed: %s", info.VID, info.PID, esp_err_to_name(err));
    interface->in_use.store(false);
    return;
  }
  err = hid_class_request_set_protocol(handle, HID_REPORT_PROTOCOL_BOOT);
  if (err == ESP_OK) {
    // Report changes only; optional for a device, so an error does not matter
    if (protocol == HID_PROTOCOL_KEYBOARD)
      hid_class_request_set_idle(handle, 0, 0);
    err = hid_host_device_start(handle);
  }
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "Setting up %04X:%04X failed: %s", info.VID, info.PID, esp_err_to_name(err));
    // Reported as a disconnect, which frees the interface
    hid_host_device_close(handle);
    return;
  }
  ESP_LOGI(TAG, "%s %04X:%04X connected", LOG_STR_ARG(protocol_name(protocol)), info.VID, info.PID);
}

// Worker task
void USBHID::restart_(const HIDInterface &interface) {
  // A device that is being unplugged also fails to read; give the driver time to notice
  vTaskDelay(pdMS_TO_TICKS(RESTART_DELAY_MS));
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
  HIDEvent event;
  while (xQueueReceive(this->events_, &event, 0) == pdTRUE) {
    // The empty report of a disconnect releases what is still pressed
    this->handle_report_(*event.interface, event.report);
    if (event.disconnected) {
      ESP_LOGI(TAG, "%s disconnected", LOG_STR_ARG(protocol_name(event.interface->protocol)));
      event.interface->in_use.store(false);
    }
  }
  this->flush_motion_();
  if (this->events_lost_.exchange(false)) {
    ESP_LOGW(TAG, "Reports lost, the main loop was blocked too long");
    for (auto &interface : this->interfaces_)
      this->handle_report_(interface, {});
  }
  // Enabled again when the driver queues an event
  this->disable_loop();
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
