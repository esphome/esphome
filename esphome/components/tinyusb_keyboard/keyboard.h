#pragma once

#if defined(USE_ESP32_VARIANT_ESP32P4) || defined(USE_ESP32_VARIANT_ESP32S2) || defined(USE_ESP32_VARIANT_ESP32S3) || \
    defined(USE_ESP32_VARIANT_ESP32S31) || defined(USE_ESP32_VARIANT_ESP32H4)

#include <atomic>

#include "esphome/core/component.h"

#ifdef USE_TINYUSB_KEYBOARD_LED_STATE
#include "esphome/components/binary_sensor/binary_sensor.h"
#endif

#include "tusb.h"
// tusb.h only pulls the HID class in when CFG_TUD_HID is set, which the static analysis build does not do
#include "class/hid/hid_device.h"

namespace esphome::tinyusb_keyboard {

static constexpr uint8_t REPORT_ID_KEYBOARD = 1;
static constexpr uint8_t REPORT_ID_CONSUMER = 2;
static constexpr uint8_t ENDPOINT_IN = 0x81;
static constexpr uint8_t POLL_INTERVAL_MS = 10;

// One HID interface carrying a keyboard and a consumer control (media keys), told apart by report id.
// Report ids rule out the boot protocol, so the interface declares no boot protocol, as TinyUSB's
// composite example does.
inline constexpr uint8_t HID_REPORT_DESCRIPTOR[] = {
    TUD_HID_REPORT_DESC_KEYBOARD(HID_REPORT_ID(REPORT_ID_KEYBOARD)),
    TUD_HID_REPORT_DESC_CONSUMER(HID_REPORT_ID(REPORT_ID_CONSUMER)),
};

// esp_tinyusb ships default configuration descriptors for CDC, MSC and NCM only, so the keyboard supplies its own
inline constexpr uint8_t CONFIGURATION_DESCRIPTOR[] = {
    TUD_CONFIG_DESCRIPTOR(1, 1, 0, TUD_CONFIG_DESC_LEN + TUD_HID_DESC_LEN, TUSB_DESC_CONFIG_ATT_REMOTE_WAKEUP, 100),
    TUD_HID_DESCRIPTOR(0, 0, HID_ITF_PROTOCOL_NONE, sizeof(HID_REPORT_DESCRIPTOR), ENDPOINT_IN, CFG_TUD_HID_EP_BUFSIZE,
                       POLL_INTERVAL_MS),
};

class TinyUSBKeyboard;

#ifdef USE_TINYUSB_KEYBOARD_LED_STATE
extern TinyUSBKeyboard *global_tinyusb_keyboard;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
#endif

class TinyUSBKeyboard final : public Component {
 public:
  TinyUSBKeyboard() {
#ifdef USE_TINYUSB_KEYBOARD_LED_STATE
    global_tinyusb_keyboard = this;
#endif
  }
  void setup() override { this->disable_loop(); }
  void loop() override;
  void dump_config() override;

  /// Press one key (HID usage id) with the given modifier bitmask; every other key is reported released.
  void press_key(uint8_t keycode, uint8_t modifiers) { this->set_keyboard_(keycode, modifiers); }
  void release_keys() { this->set_keyboard_(0, 0); }
  /// Press one consumer control usage, for example 0xE9 for volume up.
  void press_media(uint16_t usage) { this->set_consumer_(usage); }
  void release_media() { this->set_consumer_(0); }

#ifdef USE_TINYUSB_KEYBOARD_LED_STATE
  /// Called by the TinyUSB stack when the host sets a report (for example the keyboard LED state).
  void set_led_state(uint8_t led_state);

  void set_capslock_binary_sensor(binary_sensor::BinarySensor *sensor) {
    this->capslock_binary_sensor_.push_back(sensor);
  }
  void set_numlock_binary_sensor(binary_sensor::BinarySensor *sensor) {
    this->numlock_binary_sensor_.push_back(sensor);
  }
  void set_scrolllock_binary_sensor(binary_sensor::BinarySensor *sensor) {
    this->scrolllock_binary_sensor_.push_back(sensor);
  }
#endif

 protected:
  void set_keyboard_(uint8_t keycode, uint8_t modifiers);
  void set_consumer_(uint16_t usage);
  /// Sends whatever changed; a report the endpoint cannot take yet is retried from loop()
  void flush_();
#ifdef USE_TINYUSB_KEYBOARD_LED_STATE
  /// Publish the latched keyboard LED state to the configured binary sensors.
  void publish_led_state_();
#endif

  // The wanted state of each report, resent until the endpoint accepts it so a release is never lost.
  // Only the latest state is kept, so consecutive key actions need a short delay between them.
  uint16_t usage_{0};
  uint8_t keycode_{0};
  uint8_t modifiers_{0};
  bool keyboard_pending_{false};
  bool consumer_pending_{false};
  bool wakeup_requested_{false};

  // LED state reported by the host via Set_Report (bit 0: Num Lock, bit 1: Caps Lock, bit 2: Scroll Lock).
  // Cross-task state between the TinyUSB task callback and the main loop, so kept atomic.
  // On Xtensa, std::atomic<bool> compiles to out-of-line calls; use atomic<uint8_t> for flags.
#ifdef USE_TINYUSB_KEYBOARD_LED_STATE
  std::atomic<uint8_t> led_state_{0};
  std::atomic<uint8_t> led_pending_{0};
  std::vector<binary_sensor::BinarySensor *> capslock_binary_sensor_;
  std::vector<binary_sensor::BinarySensor *> numlock_binary_sensor_;
  std::vector<binary_sensor::BinarySensor *> scrolllock_binary_sensor_;
#endif
};

}  // namespace esphome::tinyusb_keyboard

#endif  // USE_ESP32_VARIANT_ESP32P4 || USE_ESP32_VARIANT_ESP32S2 || USE_ESP32_VARIANT_ESP32S3 ||
        // USE_ESP32_VARIANT_ESP32S31 || USE_ESP32_VARIANT_ESP32H4
