#include "light_move.h"

#ifdef USE_LIGHT_MOVE

#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#include <algorithm>
#include <cmath>

namespace esphome::light {

ESPHOME_LOG_TAG(TAG, "light");

// `start` is what is shown now; remote_values already holds a running transition's target. `from` and `target` are
// on a scale of `full_range` that takes full_range_ms to cross.
static void move_to(LightState *state, LightCall &call, const LightColorValues &start, LightMoveKind kind, float from,
                    float target, float full_range, int32_t full_range_ms) {
  if (full_range_ms <= 0) {
    ESP_LOGD(TAG, "'%s': light.move with a duration of %d ms changes at once", LOG_STR_ARG(state->get_log_name()),
             static_cast<int>(full_range_ms));
    call.set_transition_length(0).perform();
    return;
  }
  // At least 1 ms, so the call makes a transition that stop_move() can freeze
  const auto length = static_cast<uint32_t>(std::fabs(target - from) / full_range * static_cast<float>(full_range_ms));
  call.set_transition_length(std::max<uint32_t>(length, 1));
  state->perform_move(call, start, kind);
}

// Halfway between two colors the RGB is dim, and a call would bring it back to full: hold it at full and fold the dip
// into the brightness, which the next turn-on sets again. Never into the color brightness, where each takeover would
// dim it further: with white channels lit by the brightness, or without `dim`, the color steps up to full instead.
static void fold_rgb_dip(LightState *state, LightColorValues &values, bool dim) {
  const ColorMode mode = values.get_color_mode();
  const float level = std::max({values.get_red(), values.get_green(), values.get_blue()});
  if (!(mode & ColorCapability::RGB) || !state->is_transitioning() || level <= 0.0f || level >= 1.0f)
    return;
  values.set_red(values.get_red() / level);
  values.set_green(values.get_green() / level);
  values.set_blue(values.get_blue() / level);
  float white_level = 0.0f;
  if (mode & ColorCapability::COLD_WARM_WHITE) {
    white_level = std::max(values.get_cold_white(), values.get_warm_white());
  } else if ((mode & ColorCapability::WHITE) || (mode & ColorCapability::COLOR_TEMPERATURE)) {
    white_level = values.get_white();
  }
  if (dim && white_level == 0.0f)
    values.set_brightness(values.get_brightness() * level);
}

// At the limit already: a running move of `kind` stops, as a move the other way must not go on. Otherwise there is
// nothing to change unless a fade leads away from the limit, which the caller holds where it is, as a move light.stop
// can end. Returns whether the caller goes on.
static bool goes_on_at_limit(LightState *state, LightMoveKind kind, bool fade_leads_away) {
  if (state->is_moving(kind)) {
    state->stop_move();
    return false;
  }
  return fade_leads_away;
}

// Hold the mode, white and RGB that a running transition shows, or the call goes on to its target and a stop jumps
// there. The shown mode, or a hint of 0 or a compatible mode lets the call keep the transition's target mode.
static void hold_shown_color(LightCall &call, const LightColorValues &shown) {
  const ColorMode mode = shown.get_color_mode();
  call.set_color_mode(mode);
  if (mode & ColorCapability::WHITE)
    call.set_white(shown.get_white());
  if (mode & ColorCapability::RGB) {
    call.set_color_brightness(shown.get_color_brightness())
        .set_rgb(shown.get_red(), shown.get_green(), shown.get_blue());
  }
}

void move_brightness(LightState *state, bool up, int32_t full_range_ms, float min_brightness, float max_brightness) {
  if (!state->get_traits().supports_color_capability(ColorCapability::BRIGHTNESS)) {
    ESP_LOGW(TAG, "'%s': light.move needs brightness control", LOG_STR_ARG(state->get_log_name()));
    return;
  }
  // During a flash, the values it restores, not its own
  const LightColorValues settled = state->get_end_values();
  const bool wants_on = settled.is_on();
  if (!wants_on && !up)
    return;  // off, or fading out
  float target = up ? max_brightness : min_brightness;
  auto at_limit = [up, target](float brightness) { return up ? brightness >= target : brightness <= target; };
  LightColorValues start = state->get_shown_values();
  const bool shown_on = start.is_on();
  float white_scale = 1.0f;
  if (shown_on) {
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
    // Not at the limit, where the fade goes on
    fold_rgb_dip(state, start, !fade_at_limit);
    // A fading-in state (interlocked RGB to white) is a fraction: fold it into the brightness. From below the minimum
    // the move starts at it, as dim_relative() does, or a stop early in a turn-on leaves the light on but dark
    start.set_brightness(std::max(start.get_brightness() * start.get_state(), min_brightness));
  } else {
    start = settled;
    start.set_brightness(min_brightness);
  }
  start.set_state(true);
  const float from = start.get_brightness();
  if (at_limit(from)) {
    // A color fade or a color temperature move at the limit goes on
    if (!goes_on_at_limit(state, LightMoveKind::LIGHT_MOVE_KIND_BRIGHTNESS,
                          state->is_transitioning() && !(wants_on && at_limit(settled.get_brightness()))))
      return;
    target = from;
  }
  auto call = state->make_call();
  // A timed move to 0% stays on until it gets there; an instant one turns off explicitly, which stops an effect
  call.set_state(full_range_ms > 0 || target > 0.0f);
  call.set_brightness(target);
  // A move's channels keep the scale it started with
  const ColorMode mode = start.get_color_mode();
  if (shown_on && state->is_transitioning()) {
    hold_shown_color(call, start);
    if ((mode & ColorCapability::COLOR_TEMPERATURE) || (mode & ColorCapability::COLD_WARM_WHITE)) {
      // The one the channels show: between two color temperatures the stored one is another
      auto traits = state->get_traits();
      start.set_color_temperature(
          state->get_shown_color_temperature(start, traits.get_min_mireds(), traits.get_max_mireds()));
      call.set_color_temperature(start.get_color_temperature());
      if (!(mode & ColorCapability::COLOR_TEMPERATURE))
        call.set_cold_white(start.get_cold_white() * white_scale).set_warm_white(start.get_warm_white() * white_scale);
    }
  }
  // Saved when it ends or stops, so a reset on the way does not restore on at 0%
  if (target == 0.0f && full_range_ms > 0)
    call.set_save(false);
  move_to(state, call, start, LightMoveKind::LIGHT_MOVE_KIND_BRIGHTNESS, from, target, 1.0f, full_range_ms);
}

#ifdef USE_LIGHT_MOVE_COLOR_TEMPERATURE
void move_color_temperature(LightState *state, bool up, int32_t full_range_ms) {
  // On as shown too: a turn-on that has not been applied yet is not a light that is on, and a move would ramp the
  // brightness of its target
  LightColorValues start = state->get_shown_values();
  if (!state->get_end_values().is_on() || !start.is_on())
    return;
  // The mode the light shows; a transition to another mode that still fades it out is taken over
  const ColorMode mode = start.get_color_mode();
  if (!(mode & ColorCapability::COLOR_TEMPERATURE) && !(mode & ColorCapability::COLD_WARM_WHITE)) {
    ESP_LOGW(TAG, "'%s': light.move needs a color mode with color temperature", LOG_STR_ARG(state->get_log_name()));
    return;
  }
  auto traits = state->get_traits();
  const float min_mireds = traits.get_min_mireds();
  const float max_mireds = traits.get_max_mireds();
  // False for not a number too
  const bool has_range = min_mireds > 0.0f && max_mireds > min_mireds;
  if (!has_range) {
    ESP_LOGW(TAG, "'%s': light.move needs 0 < min_mireds < max_mireds", LOG_STR_ARG(state->get_log_name()));
    return;
  }
  // Up is more mireds (warmer), as MoveMode Up of the Move Color Temperature command in the Color Control cluster of
  // the Zigbee Cluster Library (07-5123) and the Matter Application Cluster specification
  float target = up ? max_mireds : min_mireds;
  const float shown = state->get_shown_color_temperature(start, min_mireds, max_mireds);
  // Not a number: from the far end, the whole range
  const float from = std::isfinite(shown) ? clamp(shown, min_mireds, max_mireds) : (up ? min_mireds : max_mireds);
  start.set_color_temperature(from);
  // The shown state may be a fraction (the second half of an interlocked RGB to white transition fades it in): fold it
  // into the brightness, so the move holds what is shown, not the full brightness
  start.set_brightness(start.get_brightness() * start.get_state());
  start.set_state(true);
  fold_rgb_dip(state, start, true);
  if (up ? from >= target : from <= target) {
    // A fade or a flash that leads to another color temperature is held where it is; other fades go on. Less than 1
    // mired is rounding; not a number changes nothing either
    const LightColorValues end = state->get_end_values();
    const ColorMode end_mode = end.get_color_mode();
    if (!goes_on_at_limit(
            state, LightMoveKind::LIGHT_MOVE_KIND_COLOR_TEMPERATURE,
            state->is_transitioning() &&
                ((end_mode & ColorCapability::COLOR_TEMPERATURE) || (end_mode & ColorCapability::COLD_WARM_WHITE)) &&
                std::fabs(state->get_shown_color_temperature(end, min_mireds, max_mireds) - from) >= 1.0f))
      return;
    target = from;
  }
  auto call = state->make_call();
  // Hold the brightness where it is shown, not at the target of a brightness move that runs; state, as a brightness of
  // 0 alone turns the light off
  call.set_state(true).set_brightness(start.get_brightness()).set_color_temperature(target);
  // A running change of white or of the color would go on to its target through the call, which inherits it: hold what
  // is shown
  if (state->is_transitioning())
    hold_shown_color(call, start);
  // Channels set directly, below full, keep their scale (LightState::follow_color_temperature_() does on the way), so
  // the target has it too: the settled one of remote_values, not the shown, which dips halfway through a transition.
  // Dark channels stay dark. Channels of a color temperature are at full: nothing to set. A change to another mode
  // fades only the state, so there the shown channels have the scale, and the target may have none.
  if (mode & ColorCapability::COLD_WARM_WHITE) {
    const float scale = mode == state->remote_values.get_color_mode()
                            ? state->get_channel_scale()
                            : std::max(start.get_cold_white(), start.get_warm_white());
    float cold_white;
    float warm_white;
    // The start too, or a stop before the first frame keeps the dip
    state->color_temperature_to_cwww(from, min_mireds, max_mireds, &cold_white, &warm_white, scale);
    start.set_cold_white(cold_white);
    start.set_warm_white(warm_white);
    if (scale < 1.0f) {
      state->color_temperature_to_cwww(target, min_mireds, max_mireds, &cold_white, &warm_white, scale);
      call.set_color_mode(mode).set_cold_white(cold_white).set_warm_white(warm_white);
    }
  }
  move_to(state, call, start, LightMoveKind::LIGHT_MOVE_KIND_COLOR_TEMPERATURE, from, target, max_mireds - min_mireds,
          full_range_ms);
}
#endif  // USE_LIGHT_MOVE_COLOR_TEMPERATURE

LightColorValues LightState::get_end_values() const {
  if (!this->is_transformer_running_())
    return this->remote_values;
  return this->transformer_->get_end_values(this->remote_values);
}

void LightState::perform_move(LightCall &call, const LightColorValues &start, LightMoveKind kind) {
  this->current_values = start;
  call.move_ = kind;
  call.perform();
}

void LightState::stop_move() {
  if (this->move_ == LightMoveKind::LIGHT_MOVE_KIND_NONE)
    return;
  // Only the moved attribute is replayed: a call would renormalise mid-transition RGB
  const LightColorValues shown = this->get_shown_values();
  const ColorMode mode = shown.get_color_mode();
#ifdef USE_LIGHT_MOVE_COLOR_TEMPERATURE
  const bool color_temperature = this->move_ == LightMoveKind::LIGHT_MOVE_KIND_COLOR_TEMPERATURE;
#else
  constexpr bool color_temperature = false;
#endif
  auto call = this->make_call();
  call.set_transition_length(0);
  if (color_temperature) {
    call.set_color_temperature(shown.get_color_temperature());
  } else {
    // Brightness 0 is set too, or the light turns on later at the move's target
    call.set_state(shown.get_brightness() > 0.0f).set_brightness(shown.get_brightness());
  }
  // A color temperature move sets the channels on its way. With lit RGB a brightness move brings dimmed white channels
  // back to full on its way: hold them where they are shown. With the mode, a call that sets both color temperature
  // and channels is not a conflict of modes.
  if ((mode & ColorCapability::COLD_WARM_WHITE) &&
      (color_temperature || shown.get_cold_white() != this->remote_values.get_cold_white() ||
       shown.get_warm_white() != this->remote_values.get_warm_white()))
    call.set_color_mode(mode).set_cold_white(shown.get_cold_white()).set_warm_white(shown.get_warm_white());
  call.perform();
}

}  // namespace esphome::light

#endif  // USE_LIGHT_MOVE
