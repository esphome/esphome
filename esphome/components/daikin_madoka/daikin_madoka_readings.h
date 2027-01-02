#pragma once

#include "esphome/core/defines.h"

#if defined(USE_DAIKIN_MADOKA_READINGS)

#include <array>
#include <cmath>
#include <cstdio>
#include <span>
#include <string>

#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/text_sensor/text_sensor.h"
#include "daikin_madoka_protocol.h"

namespace esphome::daikin_madoka {

// Only publish values carried by valid Madoka replies. Missing flags are unknown, never "clear".
class MadokaReadings {
 public:
  SUB_BINARY_SENSOR(controller_connected)
  SUB_TEXT_SENSOR(temperature_profile)
  SUB_BINARY_SENSOR(power)
  SUB_BINARY_SENSOR(filter_cleaning)
  SUB_BINARY_SENSOR(filter_replacement)
  SUB_BINARY_SENSOR(error)
  SUB_BINARY_SENSOR(warning)
  SUB_BINARY_SENSOR(alarm)
  SUB_BINARY_SENSOR(defrost_hot_start)
  SUB_BINARY_SENSOR(setback_active)
  SUB_BINARY_SENSOR(schedule_enabled)
  SUB_BINARY_SENSOR(holiday_enabled)
  SUB_BINARY_SENSOR(centralized_control)
  SUB_BINARY_SENSOR(forced_thermo_off)
  SUB_BINARY_SENSOR(backup_operation)
  SUB_BINARY_SENSOR(commissioning)
  SUB_BINARY_SENSOR(quick_start)
  SUB_BINARY_SENSOR(test_operation)
  SUB_BINARY_SENSOR(duty_rotation)
  SUB_BINARY_SENSOR(clean_element)
  SUB_BINARY_SENSOR(self_cleaning_filter)
  SUB_BINARY_SENSOR(dustbox)
  SUB_BINARY_SENSOR(range_enabled)

  SUB_SENSOR(room_temperature)
  SUB_SENSOR(heating_target)
  SUB_SENSOR(cooling_target)
  SUB_SENSOR(heating_minimum)
  SUB_SENSOR(cooling_minimum)
  SUB_SENSOR(heating_maximum)
  SUB_SENSOR(cooling_maximum)
  SUB_SENSOR(minimum_gap)
  SUB_SENSOR(setpoint_mode)
  SUB_SENSOR(display_contrast)
  SUB_SENSOR(display_brightness)
  SUB_SENSOR(ring_brightness)

  SUB_TEXT_SENSOR(active_fault)
  SUB_TEXT_SENSOR(last_fault)
  SUB_TEXT_SENSOR(heating_fan)
  SUB_TEXT_SENSOR(cooling_fan)
  SUB_TEXT_SENSOR(heating_fan_mask)
  SUB_TEXT_SENSOR(cooling_fan_mask)
  SUB_TEXT_SENSOR(firmware_version)
  SUB_TEXT_SENSOR(ble_version)
  SUB_TEXT_SENSOR(api_version)
  SUB_TEXT_SENSOR(capability_flags)
  SUB_TEXT_SENSOR(maintenance_flags)

  // The additional polls are independent of the regular climate refresh.
  bool has_background_reading(uint16_t cmd) const {
    switch (cmd) {
      case 0x0100:
        return this->filter_cleaning_binary_sensor_ || this->clean_element_binary_sensor_ ||
               this->self_cleaning_filter_binary_sensor_ || this->dustbox_binary_sensor_ ||
               this->filter_replacement_binary_sensor_ || this->maintenance_flags_text_sensor_ ||
               this->centralized_control_binary_sensor_ || this->forced_thermo_off_binary_sensor_ ||
               this->backup_operation_binary_sensor_ || this->commissioning_binary_sensor_ ||
               this->quick_start_binary_sensor_ || this->test_operation_binary_sensor_ ||
               this->defrost_hot_start_binary_sensor_ || this->duty_rotation_binary_sensor_ ||
               this->setback_active_binary_sensor_ || this->schedule_enabled_binary_sensor_ ||
               this->holiday_enabled_binary_sensor_ || this->error_binary_sensor_ || this->warning_binary_sensor_ ||
               this->alarm_binary_sensor_ || this->last_fault_text_sensor_ || this->active_fault_text_sensor_;
      case 0x0302:
        return this->display_contrast_sensor_ || this->display_brightness_sensor_ || this->ring_brightness_sensor_;
      case 0x0130:
        return this->firmware_version_text_sensor_ || this->ble_version_text_sensor_;
      case 0x0000:
        return this->api_version_text_sensor_ || this->capability_flags_text_sensor_;
      default:
        return false;
    }
  }

  bool parse_readings(std::span<const uint8_t> msg) {
    if (!is_valid_message(msg)) {
      return false;
    }
    // A truncated trailing field must not clear valid maintenance alarms or postpone expiry.
    for (size_t pos = MESSAGE_HEADER_SIZE; pos < msg.size();) {
      if (msg.size() - pos < 2)
        return false;
      const auto length = msg[pos + 1];
      pos += 2;
      if (length != EMPTY_ARG_LENGTH) {
        if (length > msg.size() - pos)
          return false;
        pos += length;
      }
    }
    const auto arg = [msg](uint8_t id) { return find_arg(msg, id); };
    switch (message_function_id(msg)) {
      case 0x0020: {
        const auto power = arg(0x20);
        publish_flag(this->power_binary_sensor_, power.size() == 1 && power[0] <= 1 ? power : Bytes{}, 0);
        break;
      }
      case 0x0040: {
        const auto range = arg(0x30), mode = arg(0x31), gap = arg(0x32);
        const char *profile = nullptr;
        if (has_byte(range) && range[0] == 0 && has_byte(mode) && has_byte(gap)) {
          if (mode[0] == 0 && gap[0] == 1) {
            profile = "Linked (1 °C gap)";
          } else if (mode[0] == 1 && gap[0] == 0) {
            profile = "Linked (equal)";
          } else if (mode[0] == 2 && gap[0] == 0) {
            profile = "Independent";
          }
        }
        publish_text(this->temperature_profile_text_sensor_, profile);
        publish_setpoint(this->cooling_target_sensor_, arg(0x20));
        publish_setpoint(this->heating_target_sensor_, arg(0x21));
        publish_flag(this->range_enabled_binary_sensor_, arg(0x30), 0);
        publish_byte(this->setpoint_mode_sensor_, arg(0x31));
        publish_byte(this->minimum_gap_sensor_, arg(0x32), 16);
        publish_setpoint(this->cooling_minimum_sensor_, arg(0xA2));
        publish_setpoint(this->heating_minimum_sensor_, arg(0xA3));
        publish_setpoint(this->cooling_maximum_sensor_, arg(0xB2));
        publish_setpoint(this->heating_maximum_sensor_, arg(0xB3));
        break;
      }
      case 0x0050: {
        const auto cool = arg(0x20), heat = arg(0x21);
        if ((!cool.empty() && !fan_label(cool)) || (!heat.empty() && !fan_label(heat)))
          return false;
        publish_text(this->cooling_fan_text_sensor_, fan_label(cool));
        publish_text(this->heating_fan_text_sensor_, fan_label(heat));
        publish_hex(this->cooling_fan_mask_text_sensor_, arg(0x12));
        publish_hex(this->heating_fan_mask_text_sensor_, arg(0x13));
        break;
      }
      case 0x0110:
        publish_number(this->room_temperature_sensor_, decode_room_temperature(arg(0x40)));
        break;
      case 0x0100: {
        const auto filter = arg(0x62);
        publish_flag(this->filter_cleaning_binary_sensor_, filter, 0);
        publish_flag(this->clean_element_binary_sensor_, filter, 1);
        publish_flag(this->self_cleaning_filter_binary_sensor_, filter, 2);
        publish_flag(this->dustbox_binary_sensor_, filter, 3);
        publish_flag(this->filter_replacement_binary_sensor_, filter, 4);
        publish_hex(this->maintenance_flags_text_sensor_, filter);
        const auto general = arg(0x40), special = arg(0x41);
        publish_flag(this->centralized_control_binary_sensor_, general, 0);
        publish_flag(this->forced_thermo_off_binary_sensor_, general, 1);
        publish_flag(this->backup_operation_binary_sensor_, general, 2);
        publish_flag(this->commissioning_binary_sensor_, general, 3);
        publish_flag(this->quick_start_binary_sensor_, special, 0);
        publish_flag(this->test_operation_binary_sensor_, special, 1);
        publish_flag(this->defrost_hot_start_binary_sensor_, special, 2);
        publish_flag(this->duty_rotation_binary_sensor_, special, 3);
        publish_flag(this->setback_active_binary_sensor_, arg(0x42), 0);
        publish_flag(this->schedule_enabled_binary_sensor_, arg(0x61), 0);
        publish_flag(this->holiday_enabled_binary_sensor_, arg(0x61), 1);
        const auto faults = arg(0x50);
        publish_flag(this->error_binary_sensor_, faults, 0);
        publish_flag(this->warning_binary_sensor_, faults, 1);
        publish_flag(this->alarm_binary_sensor_, faults, 2);
        // 0x90 can retain an old code after a fault clears.
        const auto code = arg(0x90);
        char formatted[12]{};
        const bool empty_code = code.size() == 4 && code[3] == 0 &&
                                ((code[1] == '0' && code[2] == '0') || (code[0] == 0 && code[1] == 0 && code[2] == 0));
        if (!empty_code && code.size() == 4 && is_code_char(code[1]) && is_code_char(code[2]) && code[3] < 100) {
          std::snprintf(formatted, sizeof(formatted), "%c%c-%02u", code[1], code[2], unsigned(code[3]));
        }
        publish_text(this->last_fault_text_sensor_, empty_code ? "None" : formatted);
        const char *active = nullptr;
        if (has_byte(faults)) {
          active = (faults[0] & 7) ? formatted : "None";
        }
        publish_text(this->active_fault_text_sensor_, active);
        break;
      }
      case 0x0302:
        // A ring-only diagnostic reply does not contain display contrast or brightness.
        if (msg.size() == 4 || !arg(0x31).empty() || !arg(0x32).empty()) {
          publish_byte(this->display_contrast_sensor_, arg(0x31), 19);
          publish_byte(this->display_brightness_sensor_, arg(0x32), 19);
        }
        publish_byte(this->ring_brightness_sensor_, arg(0x33), 19);
        break;
      case 0x0130:
        publish_version(this->firmware_version_text_sensor_, arg(0x45), 3);
        publish_version(this->ble_version_text_sensor_, arg(0x46), 2);
        break;
      case 0x0000: {
        publish_version(this->api_version_text_sensor_, arg(0x40), 3);
        char buf[12]{};
        const auto a = arg(0x10), b = arg(0x11), c = arg(0x12), d = arg(0x13);
        if (a.size() == 1 && b.size() == 1 && c.size() == 1 && d.size() == 1) {
          std::snprintf(buf, sizeof(buf), "%02X %02X %02X %02X", unsigned(a[0]), unsigned(b[0]), unsigned(c[0]),
                        unsigned(d[0]));
        }
        publish_text(this->capability_flags_text_sensor_, buf);
        break;
      }
    }
    return true;
  }

  // An empty reply invalidates the same fields as a timeout, without guessing defaults.
  void clear_group(uint16_t cmd) { parse_readings(std::array<uint8_t, 4>{4, 0, uint8_t(cmd >> 8), uint8_t(cmd)}); }
  void clear_readings() {
    for (auto cmd : {0x0020, 0x0040, 0x0050, 0x0110, 0x0100, 0x0302, 0x0130, 0x0000}) {
      clear_group(cmd);
    }
  }

 protected:
  // The fluppie/madoka decoder uses sign and magnitude and two unavailable markers
  // for indoor field 0x40. Limit this interpretation to optional readings.
  static float decode_room_temperature(std::span<const uint8_t> v) {
    if (v.size() != 1 || v[0] == 0xFF || v[0] == 0x7F) {
      return NAN;
    }
    return v[0] > 127 ? 128 - v[0] : v[0];
  }

  using Bytes = std::span<const uint8_t>;
  static bool is_code_char(uint8_t c) { return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z'); }
  static bool has_byte(Bytes v) { return v.size() == 1 && v[0] != 0xFF; }
  static void publish_flag(binary_sensor::BinarySensor *s, Bytes v, unsigned bit) {
    if (!s) {
      return;
    }
    if (has_byte(v)) {
      s->publish_state((v[0] & (1U << bit)) != 0);
    } else if (s->has_state()) {
      s->invalidate_state();
    }
  }
  static void publish_number(sensor::Sensor *s, float value) {
    if (!s) {
      return;
    }
    if (std::isfinite(value)) {
      if (!s->has_state() || s->get_state() != value) {
        s->publish_state(value);
      }
    } else if (s->has_state()) {
      s->publish_state(NAN);
      s->set_has_state(false);
    }
  }
  static float decode_target(Bytes v) {
    const float t = v.size() == 2 ? decode_setpoint(v) : NAN;
    return t >= MIN_TEMP && t <= MAX_TEMP ? t : NAN;
  }
  static void publish_setpoint(sensor::Sensor *s, Bytes v) { publish_number(s, decode_target(v)); }
  static void publish_byte(sensor::Sensor *s, Bytes v, uint8_t max_value = 254) {
    publish_number(s, has_byte(v) && v[0] <= max_value ? v[0] : NAN);
  }
  static void publish_text(text_sensor::TextSensor *s, const char *value) {
    if (!s) {
      return;
    }
    if (value && *value) {
      if (!s->has_state() || s->get_state() != value) {
        s->publish_state(value);
      }
    } else if (s->has_state()) {
      s->publish_state("unknown");
      s->set_has_state(false);
    }
  }
  static const char *fan_label(Bytes v) {
    static constexpr const char *SPEEDS[] = {"Auto", "Low", "Medium", "Medium", "Medium", "High"};
    return has_byte(v) && v[0] <= 5 ? SPEEDS[v[0]] : nullptr;
  }
  static void publish_hex(text_sensor::TextSensor *s, Bytes v) {
    char buf[3]{};
    if (has_byte(v)) {
      std::snprintf(buf, sizeof(buf), "%02X", unsigned(v[0]));
    }
    publish_text(s, buf);
  }
  static void publish_version(text_sensor::TextSensor *s, Bytes v, size_t length) {
    char buf[12]{};
    if (v.size() == length) {
      if (length == 3) {
        std::snprintf(buf, sizeof(buf), "%u.%u.%u", unsigned(v[0]), unsigned(v[1]), unsigned(v[2]));
      } else {
        std::snprintf(buf, sizeof(buf), "%u.%u", unsigned(v[0]), unsigned(v[1]));
      }
    }
    publish_text(s, buf);
  }
};

}  // namespace esphome::daikin_madoka

#endif
