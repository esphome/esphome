#include "usb_hid.h"

#if defined(USE_ESP32_VARIANT_ESP32P4) || defined(USE_ESP32_VARIANT_ESP32S2) || defined(USE_ESP32_VARIANT_ESP32S3) || \
    defined(USE_ESP32_VARIANT_ESP32S31) || defined(USE_ESP32_VARIANT_ESP32H4)

#include <algorithm>

#include "esphome/core/application.h"
#include "esphome/core/log.h"

namespace esphome::usb_hid {

ESPHOME_LOG_TAG(TAG, "usb_hid");

static constexpr uint32_t TASK_STACK_SIZE = 4096;
static constexpr UBaseType_t WORKER_TASK_PRIORITY = 4;
static constexpr UBaseType_t REQUEST_QUEUE_SIZE = 16;
/// How long the main loop keeps running without a pause after a report or a new device. The driver
/// reads one report per loop.
static constexpr uint32_t FAST_LOOP_MS = 1000;
static constexpr uint32_t RESTART_DELAY_MS = 500;

static constexpr uint8_t SETUP_ATTEMPTS = 3;
static constexpr uint32_t GONE_CHECK_MS = 10;
/// Read errors in a row after which a device is given up
static constexpr uint8_t MAX_READ_ERRORS = 5;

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
    // The worker only waits for a request, and none will come
    if (this->worker_.deallocate()) {
      vQueueDelete(this->requests_);
      this->requests_ = nullptr;
    }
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
  auto *self = static_cast<USBHID *>(arg);
  self->keep_loop_fast_();
  const HIDRequest request{
      .handle = handle, .interface = nullptr, .connection = 0, .type = HIDRequestType::HID_REQUEST_TYPE_OPEN};
  if (xQueueSend(self->requests_, &request, 0) != pdTRUE) {
    ESP_LOGW(TAG, "Too many devices at once, one is ignored");
  }
}

// Main loop
void USBHID::interface_event_cb(hid_host_device_handle_t handle, hid_host_interface_event_t event, void *arg) {
  auto *interface = static_cast<HIDInterface *>(arg);
  USBHID *self = interface->parent;
  switch (event) {
    case HID_HOST_INTERFACE_EVENT_INPUT_REPORT: {
      Report report{};
      size_t length = 0;
      if (hid_host_device_get_raw_input_report_data(handle, report.data(), report.size(), &length) != ESP_OK)
        break;
      interface->read_errors.store(0);
      if (length < (interface->protocol == HID_PROTOCOL_KEYBOARD ? REPORT_SIZE : MIN_MOUSE_REPORT_SIZE)) {
        // The device did not switch to the boot protocol. Another format would read as random keys
        if (!interface->format_warned) {
          ESP_LOGW(TAG, "%s ignored: it does not use the boot protocol (report of %u bytes)",
                   LOG_STR_ARG(protocol_name(interface->protocol)), static_cast<unsigned>(length));
        }
        interface->format_warned = true;
        break;
      }
      self->keep_loop_fast_();
      self->handle_report_(*interface, report);
      break;
    }
    case HID_HOST_INTERFACE_EVENT_TRANSFER_ERROR:
      // The driver stops reading after an error. loop() asks the worker to start again, also when its queue is full now
      interface->restart_needed = true;
      break;
    case HID_HOST_INTERFACE_EVENT_DISCONNECTED:
      self->disconnected_(*interface);
      break;
    default:
      break;
  }
}

bool USBHID::queue_request_(HIDRequestType type, HIDInterface &interface) {
  const HIDRequest request{
      .handle = interface.handle, .interface = &interface, .connection = interface.connection, .type = type};
  return xQueueSend(this->requests_, &request, 0) == pdTRUE;
}

void USBHID::disconnected_(HIDInterface &interface) {
  // The driver frees the device after this. Its transfers have ended, so a request of the worker ends at once.
  interface.gone.store(true);
  while (interface.busy.load())
    vTaskDelay(1);
  // Frees the interface in the driver
  hid_host_device_close(interface.handle);
  interface.format_warned = false;
  interface.restart_needed = false;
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
    switch (request.type) {
      case HIDRequestType::HID_REQUEST_TYPE_OPEN:
        self->open_(request.handle);
        break;
      case HIDRequestType::HID_REQUEST_TYPE_RESTART:
        self->restart_(*request.interface, request.connection);
        break;
      case HIDRequestType::HID_REQUEST_TYPE_LEDS:
        self->set_leds_(*request.interface, request.connection);
        break;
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
    interface->connection++;
    interface->read_errors.store(0);
    interface->gone.store(false);
    interface->busy.store(true);
    interface->in_use.store(true);
  }
  esp_err_t err = this->start_reading_(*interface);
  for (uint8_t attempt = 1; attempt != SETUP_ATTEMPTS && err != ESP_OK; attempt++) {
    // After a timeout, the driver refuses a new request until the answer to the last one is in
    for (uint32_t waited = 0; waited < RESTART_DELAY_MS && !interface->gone.load(); waited += GONE_CHECK_MS)
      vTaskDelay(pdMS_TO_TICKS(GONE_CHECK_MS));
    if (interface->gone.load())
      break;
    err = this->start_reading_(*interface);
  }
  if (err == ESP_OK) {
    ESP_LOGI(TAG, "%s %04X:%04X connected", LOG_STR_ARG(protocol_name(interface->protocol)), info.VID, info.PID);
    if (interface->protocol == HID_PROTOCOL_KEYBOARD)
      this->write_leds_(*interface);
  } else if (!interface->gone.load()) {
    ESP_LOGW(TAG, "Setting up %04X:%04X failed: %s. Plug it in again to retry", info.VID, info.PID,
             esp_err_to_name(err));
    interface->failed.store(true);
  }
  // The main loop can free the interface from here on
  interface->busy.store(false);
}

// Worker task
esp_err_t USBHID::start_reading_(const HIDInterface &interface) {
  esp_err_t err = hid_class_request_set_protocol(interface.handle, HID_REPORT_PROTOCOL_BOOT);
  if (err != ESP_OK)
    return err;
  // Report changes only; optional for a device, so an error does not matter
  if (interface.protocol == HID_PROTOCOL_KEYBOARD)
    hid_class_request_set_idle(interface.handle, 0, 0);
  // The driver frees the transfer when the device is unplugged, which must not happen while it is being started. The
  // main loop holds the lock while it waits for this task, so do not wait for the lock once the device is gone.
  while (!this->driver_mutex_.try_lock()) {
    if (interface.gone.load())
      return ESP_ERR_NOT_FOUND;
    vTaskDelay(1);
  }
  err = hid_host_device_start(interface.handle);
  // The driver counts the device as started even when this fails, and would refuse the next attempt
  if (err != ESP_OK)
    hid_host_device_stop(interface.handle);
  this->driver_mutex_.unlock();
  return err;
}

// Worker task
void USBHID::write_leds_(const HIDInterface &interface) {
  // A keyboard without LEDs refuses this, so an error does not matter
  uint8_t leds = this->locks_.load();
  hid_class_request_set_report(interface.handle, HID_REPORT_TYPE_OUTPUT, 0, &leds, sizeof(leds));
}

// Worker task
void USBHID::set_leds_(HIDInterface &interface, uint32_t connection) {
  {
    LockGuard lock(this->driver_mutex_);
    if (!interface.in_use.load() || interface.connection != connection || interface.failed.load())
      return;
    interface.busy.store(true);
  }
  this->write_leds_(interface);
  interface.busy.store(false);
}

// Worker task
void USBHID::restart_(HIDInterface &interface, uint32_t connection) {
  // A device that is being unplugged also fails to read; give the driver time to notice
  vTaskDelay(pdMS_TO_TICKS(RESTART_DELAY_MS));
  // Halting and starting the endpoint does not wait for the device, so the main loop can wait for this
  LockGuard lock(this->driver_mutex_);
  // Another device can be in this place by now
  if (!interface.in_use.load() || interface.connection != connection)
    return;
  if (interface.read_errors.fetch_add(1) + 1 == MAX_READ_ERRORS) {
    ESP_LOGW(TAG, "%s: too many read errors. Plug it in again to use it",
             LOG_STR_ARG(protocol_name(interface.protocol)));
    interface.failed.store(true);
    return;
  }
  esp_err_t err = hid_host_device_stop(interface.handle);
  if (err == ESP_OK)
    err = hid_host_device_start(interface.handle);
  if (err == ESP_OK) {
    ESP_LOGW(TAG, "%s: reading again after an error", LOG_STR_ARG(protocol_name(interface.protocol)));
  } else {
    ESP_LOGW(TAG, "%s: restart failed: %s. Plug it in again to use it", LOG_STR_ARG(protocol_name(interface.protocol)),
             esp_err_to_name(err));
    interface.failed.store(true);
  }
}

void USBHID::loop() {
  bool busy = false;
  {
    LockGuard lock(this->driver_mutex_);
    hid_host_handle_events(0);
    for (auto &interface : this->interfaces_) {
      busy |= interface.busy.load();
      if (interface.restart_needed && this->queue_request_(HIDRequestType::HID_REQUEST_TYPE_RESTART, interface))
        interface.restart_needed = false;
      // Reported as a disconnect, which frees the interface
      if (interface.failed.exchange(false))
        hid_host_device_close(interface.handle);
    }
  }
  this->flush_motion_();
  // The answers to the requests of the worker are handled in the main loop
  if (busy) {
    this->keep_loop_fast_();
  } else if (App.get_loop_component_start_time() - this->last_activity_ > FAST_LOOP_MS) {
    this->high_freq_.set(false);
  }
}

void USBHID::keep_loop_fast_() {
  this->last_activity_ = App.get_loop_component_start_time();
  this->high_freq_.set(true);
}

void USBHID::handle_report_(HIDInterface &interface, const Report &report) {
  const bool keyboard = interface.protocol == HID_PROTOCOL_KEYBOARD;
  if (keyboard && is_rollover_error(report))
    return;
  const Report last = interface.report;
  interface.report = report;
  if (keyboard) {
    compare_keyboard_reports(
        last, report, [this, &report](uint8_t key, bool pressed) { this->key_changed_(key, report[0], pressed); });
  } else {
    this->handle_mouse_(last, report);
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
  if (key == KEY_CAPS_LOCK) {
    this->toggle_lock_(LOCK_CAPS);
  } else if (key == KEY_NUM_LOCK) {
    this->toggle_lock_(LOCK_NUM);
  }
  const uint8_t character = key_to_ascii(key, modifiers, this->locks_.load());
  if (character != 0)
    this->send_key_(character);
}

void USBHID::toggle_lock_(uint8_t lock) {
  this->locks_.store(this->locks_.load() ^ lock);
  for (auto &interface : this->interfaces_) {
    if (interface.in_use.load() && interface.protocol == HID_PROTOCOL_KEYBOARD &&
        !this->queue_request_(HIDRequestType::HID_REQUEST_TYPE_LEDS, interface)) {
      ESP_LOGW(TAG, "The LEDs of a keyboard were not changed");
    }
  }
}

void USBHID::handle_mouse_(const Report &last, const Report &report) {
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
