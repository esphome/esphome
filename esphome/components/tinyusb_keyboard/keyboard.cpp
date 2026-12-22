#if defined(USE_ESP32_VARIANT_ESP32P4) || defined(USE_ESP32_VARIANT_ESP32S2) || defined(USE_ESP32_VARIANT_ESP32S3) || \
    defined(USE_ESP32_VARIANT_ESP32S31) || defined(USE_ESP32_VARIANT_ESP32H4)

#include "keyboard.h"
#include "esphome/core/log.h"

namespace esphome::tinyusb_keyboard {

ESPHOME_LOG_TAG(TAG, "tinyusb_keyboard");

void TinyUSBKeyboard::dump_config() {
  ESP_LOGCONFIG(TAG, "TinyUSB Keyboard");
#ifdef USE_TINYUSB_KEYBOARD_LED_STATE
  LOG_BINARY_SENSOR("  ", "Caps Lock", this->capslock_binary_sensor_);
  LOG_BINARY_SENSOR("  ", "Num Lock", this->numlock_binary_sensor_);
  LOG_BINARY_SENSOR("  ", "Scroll Lock", this->scrolllock_binary_sensor_);
#endif
}

#ifdef USE_TINYUSB_KEYBOARD_LED_STATE
// The Set_Report callback has no component argument; there is one keyboard
static TinyUSBKeyboard *global_keyboard = nullptr;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

TinyUSBKeyboard::TinyUSBKeyboard() { global_keyboard = this; }

void TinyUSBKeyboard::set_led_state(uint8_t led_state) {
  this->led_state_ = led_state;
  this->led_pending_ = 1;
  this->enable_loop_soon_any_context();
}

void TinyUSBKeyboard::publish_led_state_() {
  if (!this->led_pending_) {
    return;
  }
  this->led_pending_ = 0;
  const uint8_t led = this->led_state_;
  PUBLISH_STATE(this->capslock_binary_sensor_, (led & KEYBOARD_LED_CAPSLOCK) != 0);
  PUBLISH_STATE(this->numlock_binary_sensor_, (led & KEYBOARD_LED_NUMLOCK) != 0);
  PUBLISH_STATE(this->scrolllock_binary_sensor_, (led & KEYBOARD_LED_SCROLLLOCK) != 0);
}
#endif

void TinyUSBKeyboard::set_keyboard_(uint8_t keycode, uint8_t modifiers) {
  this->keycode_ = keycode;
  this->modifiers_ = modifiers;
  this->keyboard_pending_ = true;
  this->flush_();
}

void TinyUSBKeyboard::set_consumer_(uint16_t usage) {
  this->usage_ = usage;
  this->consumer_pending_ = true;
  this->flush_();
}

void TinyUSBKeyboard::flush_() {
#ifdef USE_TINYUSB_KEYBOARD_LED_STATE
  // A key action calls flush_() directly and may disable the loop before loop() publishes
  this->publish_led_state_();
#endif
  if (!tud_mounted()) {
    // No host is listening, and a key held from before it attached would be wrong, so drop the state
    ESP_LOGV(TAG, "No host, dropping report");
    this->keyboard_pending_ = false;
    this->consumer_pending_ = false;
    this->wakeup_requested_ = false;
    this->disable_loop();
    return;
  }
  if (tud_suspended()) {
    // A key press wakes a sleeping host, like a real keyboard; the report goes out once the bus resumes.
    // Signal once per suspend: a host that did not arm remote wakeup will not answer, and one that did
    // must not be signalled on every pass.
    if (!this->wakeup_requested_) {
      this->wakeup_requested_ = true;
      if (!tud_remote_wakeup()) {
        ESP_LOGV(TAG, "Host did not allow remote wakeup");
      }
    }
    this->enable_loop();
    return;
  }
  this->wakeup_requested_ = false;
  // tud_hid_*_report() returns false while the endpoint still holds the previous report, which is
  // what happens for a press and a release in one action list. Keep retrying so the release gets out.
  if (this->keyboard_pending_) {
    uint8_t keycodes[6] = {this->keycode_};
    if (tud_hid_keyboard_report(REPORT_ID_KEYBOARD, this->modifiers_, keycodes)) {
      this->keyboard_pending_ = false;
    }
  }
  if (this->consumer_pending_ && !this->keyboard_pending_ &&
      tud_hid_report(REPORT_ID_CONSUMER, &this->usage_, sizeof(this->usage_))) {
    this->consumer_pending_ = false;
  }
  if (this->keyboard_pending_ || this->consumer_pending_) {
    this->enable_loop();
  } else {
    this->disable_loop();
  }
}

void TinyUSBKeyboard::loop() {
#ifdef USE_TINYUSB_KEYBOARD_LED_STATE
  // Only a pending report may wake a suspended host
  if (!this->keyboard_pending_ && !this->consumer_pending_) {
    this->publish_led_state_();
    // A lock sensor automation may have sent a report that still needs a retry
    if (!this->keyboard_pending_ && !this->consumer_pending_) {
      this->disable_loop();
      return;
    }
  }
#endif
  this->flush_();
}

}  // namespace esphome::tinyusb_keyboard

// TinyUSB resolves these at link time when HID is enabled
extern "C" {
const uint8_t *tud_hid_descriptor_report_cb(uint8_t /*instance*/) {
  return esphome::tinyusb_keyboard::HID_REPORT_DESCRIPTOR;
}

uint16_t tud_hid_get_report_cb(uint8_t /*instance*/, uint8_t /*report_id*/, hid_report_type_t /*report_type*/,
                               uint8_t * /*buffer*/, uint16_t /*reqlen*/) {
  return 0;
}

// Keyboard LED state from the host
void tud_hid_set_report_cb(uint8_t /*instance*/, uint8_t report_id, hid_report_type_t report_type,
                           const uint8_t *buffer, uint16_t bufsize) {
#ifdef USE_TINYUSB_KEYBOARD_LED_STATE
  if (report_id != esphome::tinyusb_keyboard::REPORT_ID_KEYBOARD || report_type != HID_REPORT_TYPE_OUTPUT ||
      bufsize < 1) {
    return;
  }
  esphome::tinyusb_keyboard::global_keyboard->set_led_state(buffer[0]);
#endif
}
}

#endif  // USE_ESP32_VARIANT_ESP32P4 || USE_ESP32_VARIANT_ESP32S2 || USE_ESP32_VARIANT_ESP32S3 ||
        // USE_ESP32_VARIANT_ESP32S31 || USE_ESP32_VARIANT_ESP32H4
