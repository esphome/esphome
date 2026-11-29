#if defined(USE_ESP32_VARIANT_ESP32P4) || defined(USE_ESP32_VARIANT_ESP32S2) || defined(USE_ESP32_VARIANT_ESP32S3) || \
    defined(USE_ESP32_VARIANT_ESP32S31) || defined(USE_ESP32_VARIANT_ESP32H4)

#include "keyboard.h"
#include "esphome/core/log.h"

namespace esphome::tinyusb_keyboard {

ESPHOME_LOG_TAG(TAG, "tinyusb_keyboard");

void TinyUSBKeyboard::dump_config() { ESP_LOGCONFIG(TAG, "TinyUSB Keyboard"); }

#ifdef USE_TINYUSB_KEYBOARD_LED_STATE
void TinyUSBKeyboard::set_led_state(uint8_t led_state) {
  // The host's first report after enumeration is usually all locks off; publish it so the sensors
  // show a known state instead of staying unknown until a lock key is toggled.
  this->led_state_ = led_state;
  this->led_pending_ = 1;
  // set_led_state() runs on the TinyUSB task; enable_loop_soon_any_context() is safe from any task,
  // while enable_loop() would touch the main loop's component partition.
  this->enable_loop_soon_any_context();
}

void TinyUSBKeyboard::publish_led_state_() {
  if (!this->led_pending_) {
    return;
  }
  this->led_pending_ = 0;
  uint8_t led = this->led_state_;
  for (auto *s : this->capslock_binary_sensor_)
    PUBLISH_STATE(s, (led & 0x02) != 0);
  for (auto *s : this->numlock_binary_sensor_)
    PUBLISH_STATE(s, (led & 0x01) != 0);
  for (auto *s : this->scrolllock_binary_sensor_)
    PUBLISH_STATE(s, (led & 0x04) != 0);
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
  if (!tud_mounted()) {
    // No host is listening, and a key held from before it attached would be wrong, so drop the state
    ESP_LOGV(TAG, "No host, dropping report");
    this->keyboard_pending_ = false;
    this->consumer_pending_ = false;
    this->wakeup_requested_ = false;
    // The lock-state sensors keep their last published value while no host is connected; a new host
    // sends its current LED state on attach, which is published via set_led_state().
#ifdef USE_TINYUSB_KEYBOARD_LED_STATE
    if (this->led_pending_) {
      this->enable_loop();
    } else {
      this->disable_loop();
    }
#else
    this->disable_loop();
#endif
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
#ifdef USE_TINYUSB_KEYBOARD_LED_STATE
    if (this->led_pending_) {
      this->enable_loop();
    } else {
      this->disable_loop();
    }
#else
    this->disable_loop();
#endif
  }
}

void TinyUSBKeyboard::loop() {
  // Publish any pending LED state first so it's not lost when flush_() disables the loop.
#ifdef USE_TINYUSB_KEYBOARD_LED_STATE
  this->publish_led_state_();
#endif
  // flush_() may request remote wakeup and resend reports; only run it for a pending outgoing
  // report so an LED-only update never wakes a suspended host.
  if (this->keyboard_pending_ || this->consumer_pending_) {
    this->flush_();
  } else {
    this->disable_loop();
#ifdef USE_TINYUSB_KEYBOARD_LED_STATE
    if (this->led_pending_) {
      this->enable_loop();
    }
#endif
  }
}

#ifdef USE_TINYUSB_KEYBOARD_LED_STATE
TinyUSBKeyboard *global_tinyusb_keyboard = nullptr;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
#endif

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

// Keyboard LED state from the host (Set_Report, output report id 1, LED byte: bit 0 Num Lock,
// bit 1 Caps Lock, bit 2 Scroll Lock).
void tud_hid_set_report_cb(uint8_t /*instance*/, uint8_t report_id, hid_report_type_t report_type,
                           const uint8_t *buffer, uint16_t bufsize) {
#ifdef USE_TINYUSB_KEYBOARD_LED_STATE
  if (report_id != esphome::tinyusb_keyboard::REPORT_ID_KEYBOARD || report_type != HID_REPORT_TYPE_OUTPUT ||
      bufsize < 1 || esphome::tinyusb_keyboard::global_tinyusb_keyboard == nullptr) {
    return;
  }
  esphome::tinyusb_keyboard::global_tinyusb_keyboard->set_led_state(buffer[0]);
#endif
}
}

#endif  // USE_ESP32_VARIANT_ESP32P4 || USE_ESP32_VARIANT_ESP32S2 || USE_ESP32_VARIANT_ESP32S3 ||
        // USE_ESP32_VARIANT_ESP32S31 || USE_ESP32_VARIANT_ESP32H4
