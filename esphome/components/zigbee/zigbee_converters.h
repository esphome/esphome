#pragma once

#include "esphome/core/defines.h"
#if defined(USE_ZIGBEE) && defined(USE_LIGHT_BRIGHTNESS)

#include "esphome/components/light/color_mode.h"

namespace esphome::light {
class LightState;
}  // namespace esphome::light

namespace esphome::zigbee {

// Values of the ColorMode attribute of the Color Control cluster
static constexpr uint8_t ZB_COLOR_MODE_XY = 0x01;
static constexpr uint8_t ZB_COLOR_MODE_COLOR_TEMPERATURE = 0x02;

// Conversion between float 0.0 - 1.0 scale and Zigbee uint8_t scale 1 - 254 with 255 = NaN.
// theoretically 1 should map to the minimum brightness the light can still show, so should
// set this to 0+eps.
float level_to_brightness(uint8_t level);

uint8_t brightness_to_level(float brightness);

// Zigbee color temperature in mireds from 1 to 65279.
uint16_t convert_color_temp(float ct);

float convert_color_temp(uint16_t ct);

// Color temperature (when the light exposes it and either uses white or color temperature now or has no XY),
// otherwise XY.
uint8_t get_color_mode(light::ColorMode mode, bool has_xy, bool has_ct);

/// A transition length in ms as a Zigbee transition time in 1/10 s, held at 0xFFFE: in the transition time of a
/// Level Control command 0xFFFF means "use OnOffTransitionTime", so it is kept out of the attribute too.
uint16_t transition_time_from_ms(uint32_t ms);

/// The ColorMode attribute for the publish of a Zigbee call: the mode of the call's target, which the light may have
/// picked differently from the one Zigbee set. Not the reported values, which during a transition that publishes on
/// an interval still hold the mode from before the call.
uint8_t call_color_mode(const light::LightState &state, bool has_xy, bool has_ct);

// This follows Home Assistant's color_RGB_to_xy() conversion. ESPHome uses
// normalized RGB channel values instead of Home Assistant's 0-255 values, and
// Zigbee stores each resulting CIE xy component as a 16-bit value.
void rgb_to_xy(float red, float green, float blue, uint16_t &x, uint16_t &y);

// This follows Home Assistant's color_xy_to_RGB() conversion. Zigbee provides
// CIE xy as 16-bit values while ESPHome expects normalized RGB channels. False when y is 0.
bool xy_to_rgb(uint16_t zb_x, uint16_t zb_y, float &red, float &green, float &blue);

// Get closest color temp from xy. Zigbee provides CIE xy and ct as 16-bit values.
uint16_t xy_to_ct(uint16_t zb_x, uint16_t zb_y, uint16_t ct_min, uint16_t ct_max);
}  // namespace esphome::zigbee
#endif
