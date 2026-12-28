#include "automation.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#include <algorithm>
#include <cmath>

namespace esphome::light {

bool dim_relative(LightState *state, LightCall &call, float relative_brightness, float min_brightness,
                  float max_brightness, LimitMode limit_mode) {
  float cur;
  state->remote_values.as_brightness(&cur);
  if ((limit_mode == LimitMode::DO_NOTHING) && ((cur < min_brightness) || (cur > max_brightness))) {
    return false;
  }
  float new_brightness = clamp(cur + relative_brightness, min_brightness, max_brightness);
  call.set_state(new_brightness != 0.0f);
  call.set_brightness(new_brightness);
  return true;
}

void cycle_effect(LightState *state, bool forward, bool include_none) {
  size_t count = state->get_effect_count();
  if (count == 0) {
    return;
  }
  uint32_t current = state->get_current_effect_index();
  uint32_t next;
  if (include_none) {
    uint32_t total = static_cast<uint32_t>(count) + 1;
    next = forward ? (current + 1) % total : (current + total - 1) % total;
  } else if (forward) {
    next = (current % static_cast<uint32_t>(count)) + 1;
  } else {
    next = (current <= 1) ? static_cast<uint32_t>(count) : current - 1;
  }
  auto call = state->turn_on();
  call.set_effect(next);
  call.perform();
}

#ifdef USE_LIGHT_MOVE
ESPHOME_LOG_TAG(TAG, "light");

// `start` is what is shown now; remote_values already holds a running transition's target
static void move_to(LightState *state, LightCall &call, const LightColorValues &start, float from, float target,
                    int32_t full_range_ms) {
  if (full_range_ms <= 0) {
    ESP_LOGD(TAG, "'%s': light.move with a duration of %d ms changes at once", LOG_STR_ARG(state->get_log_name()),
             static_cast<int>(full_range_ms));
    call.set_transition_length(0).perform();
    return;
  }
  // At least 1 ms, so the call makes a transition that stop_move() can freeze
  const auto length = static_cast<uint32_t>(std::fabs(target - from) * static_cast<float>(full_range_ms));
  call.set_transition_length(std::max<uint32_t>(length, 1));
  state->perform_move(call, start);
}

void move_brightness(LightState *state, bool up, int32_t full_range_ms, float min_brightness, float max_brightness) {
  if (!state->get_traits().supports_color_capability(ColorCapability::BRIGHTNESS)) {
    ESP_LOGW(TAG, "'%s': light.move needs brightness control", LOG_STR_ARG(state->get_log_name()));
    return;
  }
  const bool wants_on = state->remote_values.is_on();
  if (!wants_on && !up)
    return;  // off, or fading out
  float target = up ? max_brightness : min_brightness;
  auto at_limit = [up, target](float brightness) { return up ? brightness >= target : brightness <= target; };
  LightColorValues start = state->get_shown_values();
  const bool shown_on = start.is_on();
  float white_scale = 1.0f;
  if (shown_on) {
    const LightColorValues &settled = state->remote_values;
    const ColorMode shown_mode = start.get_color_mode();
    const bool fade_at_limit = wants_on && at_limit(start.get_brightness()) && at_limit(settled.get_brightness());
    // Halfway between two color temperatures both channels are dim: fold that into the brightness too, or the move
    // holds it and the light never gets back to full. Lit RGB shares the brightness and would drop with it: there the
    // move brings the channels back to full on its way. Not at the limit, where the fade goes on
    if ((shown_mode & ColorCapability::COLD_WARM_WHITE) && shown_mode == settled.get_color_mode() && !fade_at_limit) {
      const float level = std::max(start.get_cold_white(), start.get_warm_white());
      const float full = std::max(settled.get_cold_white(), settled.get_warm_white());
      if (level > 0.0f && level < full) {
        white_scale = full / level;
        if (!(start.get_color_mode() & ColorCapability::RGB) || start.get_color_brightness() == 0.0f) {
          start.set_brightness(start.get_brightness() / white_scale);
          start.set_cold_white(start.get_cold_white() * white_scale);
          start.set_warm_white(start.get_warm_white() * white_scale);
          white_scale = 1.0f;
        }
      }
    }
    // Halfway between two colors the RGB is dim too, and the call would bring it back to full: hold it at full and
    // fold the dip into the brightness, which the next turn-on sets again. What would take it below min_brightness, or
    // dim white channels lit by it, goes into the color brightness
    const float rgb_level = std::max({start.get_red(), start.get_green(), start.get_blue()});
    if ((shown_mode & ColorCapability::RGB) && state->is_transitioning() && rgb_level > 0.0f && rgb_level < 1.0f) {
      start.set_red(start.get_red() / rgb_level);
      start.set_green(start.get_green() / rgb_level);
      start.set_blue(start.get_blue() / rgb_level);
      float white_level = 0.0f;
      if (shown_mode & ColorCapability::COLD_WARM_WHITE) {
        white_level = std::max(start.get_cold_white(), start.get_warm_white());
      } else if ((shown_mode & ColorCapability::WHITE) || (shown_mode & ColorCapability::COLOR_TEMPERATURE)) {
        white_level = start.get_white();
      }
      const float shown_brightness = start.get_brightness() * start.get_state();
      float brightness_fold = 1.0f;
      if (!fade_at_limit && white_level == 0.0f && shown_brightness > 0.0f)
        brightness_fold = std::min(std::max(rgb_level, min_brightness / shown_brightness), 1.0f);
      start.set_brightness(start.get_brightness() * brightness_fold);
      start.set_color_brightness(start.get_color_brightness() * rgb_level / brightness_fold);
    }
    // A fading-in state (interlocked RGB to white) is a fraction: fold it into the brightness. From below the minimum
    // the move starts at it, as dim_relative() does, or a stop early in a turn-on leaves the light on but dark
    start.set_brightness(std::max(start.get_brightness() * start.get_state(), min_brightness));
  } else {
    start = state->remote_values;
    start.set_brightness(min_brightness);
  }
  start.set_state(true);
  const float from = start.get_brightness();
  if (at_limit(from)) {
    // Already at this limit: a move the other way must not go on
    if (state->is_moving()) {
      state->stop_move();
      return;
    }
    // Nothing to change, unless a fade leads away from the limit (a color fade at the limit goes on); a flash leads to
    // the values it restores
    const LightColorValues end = state->get_end_values();
    if (!state->is_transitioning() || (end.is_on() && at_limit(end.get_brightness())))
      return;
    // Hold a fade the other way where it is, as a move light.stop can end
    target = from;
  }
  auto call = state->make_call();
  // A timed move to 0% stays on until it gets there; an instant one turns off explicitly, which stops an effect
  call.set_state(full_range_ms > 0 || target > 0.0f);
  call.set_brightness(target);
  // Hold what a running transition shows, or a stop jumps to its target
  const ColorMode mode = start.get_color_mode();
  if (shown_on && state->is_transitioning()) {
    // The shown mode, or a hint of 0 or a compatible mode lets the call keep the transition's target mode
    call.set_color_mode(mode);
    if ((mode & ColorCapability::COLOR_TEMPERATURE) || (mode & ColorCapability::COLD_WARM_WHITE)) {
      call.set_color_temperature(start.get_color_temperature());
      if (!(mode & ColorCapability::COLOR_TEMPERATURE))
        call.set_cold_white(start.get_cold_white() * white_scale).set_warm_white(start.get_warm_white() * white_scale);
    }
    if (mode & ColorCapability::WHITE)
      call.set_white(start.get_white());
    if (mode & ColorCapability::RGB) {
      call.set_color_brightness(start.get_color_brightness())
          .set_rgb(start.get_red(), start.get_green(), start.get_blue());
    }
  }
  // Saved when it ends or stops, so a reset on the way does not restore on at 0%
  if (target == 0.0f && full_range_ms > 0)
    call.set_save(false);
  move_to(state, call, start, from, target, full_range_ms);
}
#endif

}  // namespace esphome::light
