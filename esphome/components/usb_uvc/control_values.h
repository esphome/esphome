#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

#include "esphome/core/helpers.h"

namespace esphome::usb_uvc {

/// How the value of an entity relates to the value of the camera.
enum class ValueType : uint8_t {
  VALUE_TYPE_PERCENT,        // 0 to 100 % of the range the camera reports
  VALUE_TYPE_KELVIN,         // the value itself
  VALUE_TYPE_MILLISECONDS,   // the camera counts in 0.1 ms
  VALUE_TYPE_INDEX,          // the value itself, also for on and off
  VALUE_TYPE_EXPOSURE_MODE,  // one bit for each mode
};

/// What the camera reports for a control. For the exposure mode, step is the set of modes that the camera has.
struct ControlRange {
  int32_t min{0};
  int32_t max{0};
  int32_t step{1};
};

/// The units of a camera that have controls, or 0 for one it does not have.
struct ControlUnits {
  uint8_t processing_unit{0};
  uint8_t camera_terminal{0};
};

// Bits of the auto-exposure mode control
static constexpr uint8_t EXPOSURE_MODE_MANUAL = 0x01;
static constexpr uint8_t EXPOSURE_MODE_AUTO = 0x02;
static constexpr uint8_t EXPOSURE_MODE_SHUTTER_PRIORITY = 0x04;
static constexpr uint8_t EXPOSURE_MODE_APERTURE_PRIORITY = 0x08;

/// Whether the camera reports a range for this type of value.
inline bool has_range(ValueType type) {
  return type != ValueType::VALUE_TYPE_INDEX && type != ValueType::VALUE_TYPE_EXPOSURE_MODE;
}

/// The size of the value in a control transfer.
inline uint8_t control_length(ValueType type) {
  switch (type) {
    case ValueType::VALUE_TYPE_MILLISECONDS:
      return 4;
    case ValueType::VALUE_TYPE_PERCENT:
    case ValueType::VALUE_TYPE_KELVIN:
      return 2;
    case ValueType::VALUE_TYPE_INDEX:
    case ValueType::VALUE_TYPE_EXPOSURE_MODE:
      return 1;
  }
  return 1;
}

/// Find the units of one camera in a configuration descriptor, which can hold several cameras.
inline ControlUnits find_control_units(const uint8_t *config, size_t length, uint8_t camera_index) {
  static constexpr uint8_t DESC_TYPE_INTERFACE = 0x04;
  static constexpr uint8_t INTERFACE_DESC_SIZE = 9;
  static constexpr uint8_t CLASS_VIDEO = 0x0E;
  static constexpr uint8_t SUBCLASS_VIDEO_CONTROL = 0x01;
  // USB Video Class 1.5, tables 3-4, 3-6 and 3-9
  static constexpr uint8_t DESC_TYPE_CS_INTERFACE = 0x24;
  static constexpr uint8_t VC_INPUT_TERMINAL = 0x02;
  static constexpr uint8_t VC_PROCESSING_UNIT = 0x05;
  static constexpr uint16_t ITT_CAMERA = 0x0201;

  ControlUnits units;
  int camera = -1;
  bool in_camera = false;
  for (size_t pos = 0; pos + 2 < length;) {
    const uint8_t *desc = config + pos;
    if (desc[0] < 2 || pos + desc[0] > length)
      break;
    if (desc[1] == DESC_TYPE_INTERFACE && desc[0] >= INTERFACE_DESC_SIZE) {
      const bool control = desc[5] == CLASS_VIDEO && desc[6] == SUBCLASS_VIDEO_CONTROL;
      if (control)
        camera++;
      in_camera = control && camera == camera_index;
    } else if (in_camera && desc[1] == DESC_TYPE_CS_INTERFACE && desc[0] >= 6) {
      if (desc[2] == VC_PROCESSING_UNIT && units.processing_unit == 0) {
        units.processing_unit = desc[3];
      } else if (desc[2] == VC_INPUT_TERMINAL && units.camera_terminal == 0 &&
                 encode_uint16(desc[5], desc[4]) == ITT_CAMERA) {
        units.camera_terminal = desc[3];
      }
    }
    pos += desc[0];
  }
  return units;
}

/// A little endian value in a zeroed buffer of 4 bytes; only values of 2 bytes can be signed.
inline int32_t decode_control(const uint8_t *data, bool is_signed) {
  return is_signed ? encode_value_le<int16_t>(data) : static_cast<int32_t>(encode_value_le<uint32_t>(data));
}

/// The value for the camera, on the nearest of its steps.
inline int32_t control_to_raw(float value, ValueType type, const ControlRange &range) {
  // Kept as a fraction until the rounding to a step, so that the nearest step is found
  float raw{0};
  switch (type) {
    case ValueType::VALUE_TYPE_EXPOSURE_MODE:
      if (value != 0.0f)
        return (range.step & EXPOSURE_MODE_AUTO) != 0 ? EXPOSURE_MODE_AUTO : EXPOSURE_MODE_APERTURE_PRIORITY;
      return (range.step & EXPOSURE_MODE_MANUAL) != 0 ? EXPOSURE_MODE_MANUAL : EXPOSURE_MODE_SHUTTER_PRIORITY;
    case ValueType::VALUE_TYPE_INDEX:
      return lroundf(value);
    case ValueType::VALUE_TYPE_PERCENT:
      raw = range.min + value * static_cast<float>(range.max - range.min) / 100.0f;
      break;
    case ValueType::VALUE_TYPE_MILLISECONDS:
      raw = value * 10.0f;
      break;
    case ValueType::VALUE_TYPE_KELVIN:
      raw = value;
      break;
  }
  const int64_t step = std::max<int32_t>(range.step, 1);
  const float offset = std::clamp<float>(raw, range.min, range.max) - static_cast<float>(range.min);
  const int64_t steps = llroundf(offset / static_cast<float>(step));
  return range.min + std::min<int64_t>(steps, (range.max - range.min) / step) * step;
}

/// The value for the entity.
inline float control_from_raw(int32_t raw, ValueType type, const ControlRange &range) {
  switch (type) {
    case ValueType::VALUE_TYPE_PERCENT:
      return roundf(100.0f * static_cast<float>(raw - range.min) / static_cast<float>(range.max - range.min));
    case ValueType::VALUE_TYPE_MILLISECONDS:
      return static_cast<float>(raw) / 10.0f;
    case ValueType::VALUE_TYPE_EXPOSURE_MODE:
      return (raw & (EXPOSURE_MODE_AUTO | EXPOSURE_MODE_APERTURE_PRIORITY)) != 0 ? 1.0f : 0.0f;
    default:
      return raw;
  }
}

}  // namespace esphome::usb_uvc
