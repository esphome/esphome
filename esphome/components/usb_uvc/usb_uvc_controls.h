#pragma once

#include "esphome/core/defines.h"

#ifdef USE_USB_UVC_CONTROLS

#include <cstdint>

#ifdef USE_NUMBER
#include "esphome/components/number/number.h"
#endif
#ifdef USE_SELECT
#include "esphome/components/select/select.h"
#endif
#ifdef USE_SWITCH
#include "esphome/components/switch/switch.h"
#endif

namespace esphome::usb_uvc {

/// Picture controls of a camera: numbers first, then switches, then the one select.
enum Control : uint8_t {
  CONTROL_BRIGHTNESS = 0,
  CONTROL_CONTRAST,
  CONTROL_SATURATION,
  CONTROL_HUE,
  CONTROL_SHARPNESS,
  CONTROL_GAMMA,
  CONTROL_GAIN,
  CONTROL_BACKLIGHT_COMPENSATION,
  CONTROL_FOCUS,
  CONTROL_ZOOM,
  CONTROL_WHITE_BALANCE_TEMPERATURE,
  CONTROL_EXPOSURE_TIME,
  CONTROL_AUTO_WHITE_BALANCE,
  CONTROL_AUTO_EXPOSURE,
  CONTROL_AUTO_FOCUS,
  CONTROL_POWER_LINE_FREQUENCY,
  CONTROL_COUNT,
  CONTROL_FIRST_SWITCH = CONTROL_AUTO_WHITE_BALANCE,
};

}  // namespace esphome::usb_uvc

#endif
