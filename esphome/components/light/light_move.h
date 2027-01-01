#pragma once

#include "esphome/core/defines.h"

#ifdef USE_LIGHT_MOVE

#include "light_state.h"

namespace esphome::light {

/// light.move on brightness, at a speed that crosses 0-100% in full_range_ms. See the light.move docs for behaviour.
void move_brightness(LightState *state, bool up, int32_t full_range_ms, float min_brightness, float max_brightness);
#ifdef USE_LIGHT_MOVE_COLOR_TEMPERATURE
/// light.move on color temperature: UP IS WARMER (more mireds), toward the light's max_mireds, and down is colder,
/// toward its min_mireds, at a constant speed that crosses the whole range in full_range_ms; 0 or less changes at
/// once. Only for a light that is on, in a mode with color temperature. It holds the brightness where it is shown, and
/// stops a running move of color temperature, not of brightness, when the light is at the limit already.
void move_color_temperature(LightState *state, bool up, int32_t full_range_ms);
#endif

}  // namespace esphome::light

#endif  // USE_LIGHT_MOVE
