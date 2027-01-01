#include "light_state.h"
#include "esp_color_correction.h"
#include "esphome/core/defines.h"
#ifdef USE_LIGHT_TRANSITION_PUBLISH_INTERVAL
#include "esphome/core/application.h"
#endif
#include "esphome/core/controller_registry.h"
#include "esphome/core/log.h"
#include <cmath>
#include "light_output.h"
#include "transformers.h"

namespace esphome::light {

ESPHOME_LOG_TAG(TAG, "light");

#ifdef USE_LIGHT_BRIGHTNESS
// Colour modes are bitmasks of capabilities. A mode the light doesn't support may be a bare set of
// required capabilities (see restore_state.py's colour mode inference): use the first supported
// mode that provides all of them, or leave it unchanged if there is none.
static ColorMode resolve_color_mode(const LightTraits &traits, ColorMode requested) {
  if (requested == ColorMode::UNKNOWN || traits.supports_color_mode(requested))
    return requested;
  auto wanted = static_cast<uint8_t>(requested);
  for (ColorMode mode : traits.get_supported_color_modes()) {
    if ((static_cast<uint8_t>(mode) & wanted) == wanted)
      return mode;
  }
  return requested;
}
#endif

LightState::LightState(LightOutput *output) : output_(output) {}

LightTraits LightState::get_traits() { return this->output_->get_traits(); }
LightCall LightState::turn_on() { return this->make_call().set_state(true); }
LightCall LightState::turn_off() { return this->make_call().set_state(false); }
LightCall LightState::toggle() { return this->make_call().set_state(!this->remote_values.is_on()); }
LightCall LightState::make_call() { return LightCall(this); }

void LightState::setup() {
  this->output_->setup_state(this);
  for (auto *effect : this->effects_) {
    effect->init_internal(this);
  }

  // Start with loop disabled if idle - respects any effects/transitions set up during initialization
  this->disable_loop_if_idle_();

  auto call = this->make_call();
  LightStateRTCState recovered{};
  bool restored = false;
#ifdef USE_LIGHT_PREFERENCES
  if (this->save_enabled_) {
    this->rtc_ = this->make_entity_preference<LightStateRTCState>();
    restored = this->rtc_.load(&recovered);
  }
#endif
  if (this->state_callback_) {
    this->state_callback_(recovered, restored);
    this->state_callback_ = nullptr;  // One-shot — no longer needed
  }

  call.set_state(recovered.state);
#ifdef USE_LIGHT_BRIGHTNESS
  // When supported color temperature range is known, initialize color temperature setting within bounds.
  auto traits = this->get_traits();
  float min_mireds = traits.get_min_mireds();
  if (min_mireds > 0) {
    this->remote_values.set_color_temperature(min_mireds);
    this->current_values.set_color_temperature(min_mireds);
  }

  // A light coming up on boot must never end up on-but-invisible: if the resolved restore
  // state is on but its brightness is zero (e.g. a stale/persisted value from before a
  // forced-on restore mode, or an inverted restore flipping a dim-to-0 off state to on),
  // reset it to full brightness.
  if (recovered.state && recovered.brightness == 0.0f) {
    recovered.brightness = 1.0f;
  }

  call.set_color_mode_if_supported(resolve_color_mode(traits, recovered.color_mode));
  call.set_brightness_if_supported(recovered.brightness);
  call.set_color_brightness_if_supported(recovered.color_brightness);
  call.set_red_if_supported(recovered.red);
  call.set_green_if_supported(recovered.green);
  call.set_blue_if_supported(recovered.blue);
  call.set_white_if_supported(recovered.white);
  call.set_color_temperature_if_supported(recovered.color_temp);
  call.set_cold_white_if_supported(recovered.cold_white);
  call.set_warm_white_if_supported(recovered.warm_white);
#endif
  if (recovered.state && recovered.effect != 0 && this->supports_effects()) {
    call.set_effect(recovered.effect);
  } else {
#ifdef USE_LIGHT_RESUME_EFFECT
    // An off light cannot start its effect now; keep it for the first turn-on instead
    this->previous_effect_index_ = this->supports_effects() ? recovered.effect : 0;
#endif  // USE_LIGHT_RESUME_EFFECT
    // Not set_transition_length_if_supported(): without a known color mode it would leave the default transition,
    // a fade that only runs from loop(). perform() drops a 0 transition, also for lights without transitions.
    call.set_transition_length(0);
  }
  call.perform();
#ifdef USE_LIGHT_WRITE_ON_SETUP
  // Otherwise the output is first written from loop(), which only runs once every component is set up. A restored
  // effect is first applied there, once whatever it uses is set up.
  if (this->write_on_setup_)
    this->write_start_up_state();
#endif  // USE_LIGHT_WRITE_ON_SETUP
}
void LightState::dump_config() {
  ESP_LOGCONFIG(TAG, "Light '%s'", LOG_STR_ARG(this->get_log_name()));
  auto traits = this->get_traits();
#ifndef USE_LIGHT_BRIGHTNESS
  // Every light in this build is declared on/off only, so brightness and color requests are dropped
  if (traits.supports_color_capability(ColorCapability::BRIGHTNESS)) {
    ESP_LOGE(TAG, "  Has brightness but is LightType.BINARY");
  }
#else
  if (traits.supports_color_capability(ColorCapability::BRIGHTNESS)) {
#ifdef USE_LIGHT_GAMMA_LUT
    // Read the stored gamma * 100 directly so dump_config does not pull in get_gamma_correct()
    const unsigned gamma_x100 =
        this->gamma_table_ != nullptr ? progmem_read_uint16(&this->gamma_table_->gamma_x100) : 0;
#else
    const unsigned gamma_x100 = 0;
#endif
    ESP_LOGCONFIG(TAG,
                  "  Default Transition Length: %.1fs\n"
                  "  Gamma Correct: %u.%02u",
                  this->default_transition_length_ / 1e3f, gamma_x100 / 100, gamma_x100 % 100);
#ifdef USE_LIGHT_TRANSITION_PUBLISH_INTERVAL
    // The define is build wide; only lights that set the option have an interval
    if (this->transition_state_publish_interval_ != 0) {
      ESP_LOGCONFIG(TAG, "  Transition State Publish Interval: %" PRIu32 "ms",
                    this->transition_state_publish_interval_);
    }
#endif
  }
  if (traits.supports_color_capability(ColorCapability::COLOR_TEMPERATURE)) {
    ESP_LOGCONFIG(TAG,
                  "  Min Mireds: %.1f\n"
                  "  Max Mireds: %.1f",
                  traits.get_min_mireds(), traits.get_max_mireds());
  }
#endif
}
void LightState::loop() {
  this->apply_effect_and_transformer_();
  this->write_if_pending_();
}

void LightState::apply_effect_and_transformer_() {
  // Apply effect (if any)
  auto *effect = this->get_active_effect_();
  if (effect != nullptr) {
    effect->apply();
  }

  // Apply transformer (if any)
  if (this->is_transformer_running_()) {
    auto values = this->transformer_->apply();
    this->is_transformer_active_ = true;
    if (values.has_value()) {
      this->current_values = *values;
#ifdef USE_LIGHT_MOVE_COLOR_TEMPERATURE
      // The channels follow the color temperature; a straight line between their levels is dim halfway. A move of
      // brightness leaves the channels to the transition, which lerps them to the target.
      if (this->move_ == LightMoveKind::LIGHT_MOVE_KIND_COLOR_TEMPERATURE)
        this->follow_color_temperature_();
#endif
      this->output_->update_state(this);
      this->next_write_ = true;
    }

    const bool finished = this->transformer_->is_finished();
#ifdef USE_LIGHT_TRANSITION_PUBLISH_INTERVAL
    if (this->transition_publish_enabled_ && !finished) {
      const uint32_t now = App.get_loop_component_start_time();
      if (now - this->last_transition_state_publish_ >= this->transition_state_publish_interval_) {
        this->publish_state_(LightPublishReason::LIGHT_PUBLISH_REASON_TRANSITION_STEP);
        this->last_transition_state_publish_ = now;
      }
    }
#endif

    if (finished) {
#ifdef USE_LIGHT_CALLER_ID
      CallerIdScope caller_id_scope(*this, this->transformer_caller_id_);
#endif
      // if the transition has written directly to the output, current_values is outdated, so update it
      this->current_values = this->transformer_->get_target_values();
#ifdef USE_LIGHT_MOVE
      // Like Matter's MoveWithOnOff: a brightness move to 0% turns the light off at the end. A color temperature move
      // holds the brightness, so it never ends dark.
      const bool move_ended_dark = this->move_ == LightMoveKind::LIGHT_MOVE_KIND_BRIGHTNESS &&
                                   this->current_values.is_on() && this->current_values.get_brightness() == 0.0f;
#endif
      this->transformer_->stop();
      this->is_transformer_active_ = false;
      this->end_transformer_();
#ifdef USE_LIGHT_MOVE
      this->move_ = LightMoveKind::LIGHT_MOVE_KIND_NONE;
      if (move_ended_dark) {
        // Before the listeners run, so a command of theirs is not overwritten
        auto call = this->make_call();
        call.set_state(false).set_transition_length(0);
#ifdef USE_LIGHT_CALLER_ID
        call.set_caller_id(this->transformer_caller_id_);
#endif
        call.perform();
        this->disable_loop_if_idle_();
        return;
      }
#endif
#ifdef USE_LIGHT_TRANSITION_PUBLISH_INTERVAL
      if (this->transition_publish_enabled_) {
        // Report the end state from remote_values; a flash's stop() left publishing to us
        this->transition_publish_enabled_ = false;
        LightPublishReason reason = LightPublishReason::LIGHT_PUBLISH_REASON_TRANSITION_END;
#ifdef USE_LIGHT_PUBLISH_REASON
        if (this->flash_end_pending_) {
          this->flash_end_pending_ = false;
          reason = LightPublishReason::LIGHT_PUBLISH_REASON_FLASH_END;
        }
#endif
        this->publish_state_(reason);
      }
#endif
      this->target_state_reached_callback_.call();

      // Disable loop if idle (no transformer and no effect)
      this->disable_loop_if_idle_();
    }
  }
}

void LightState::write_if_pending_() {
  if (this->next_write_) {
    this->next_write_ = false;
    this->output_->write_state(this);
    // Disable loop if idle (no transformer and no effect)
    this->disable_loop_if_idle_();
  }
}

bool LightState::set_external_state(const LightColorValues &values) {
  // Either would write its own values over the reported ones
  if (this->next_write_ || this->is_transformer_running_()) {
    return false;
  }
#ifdef USE_LIGHT_CALLER_ID
  CallerIdScope caller_id_scope(*this, LightCallerId::LIGHT_CALLER_ID_NONE);
#endif
  const bool had_effect = this->active_effect_index_ != 0;
  this->stop_effect_();  // schedules no write, unlike a call that sets effect 0
  if (!had_effect && values == this->remote_values && values == this->current_values) {
    return true;  // nothing new to tell
  }
  this->current_values = values;
  this->remote_values = values;
  // Reached at once, as after an instant call, and told before the publish like there: an
  // automation run by the publish may change the light again, and its own call reports that
  this->target_state_reached_callback_.call();
  this->publish_state();
  return true;
}

float LightState::get_shown_color_temperature(const LightColorValues &values, float min_mireds,
                                              float max_mireds) const {
  const ColorMode mode = values.get_color_mode();
  // A move of color temperature keeps the scale of the channels it started from: the stronger one is at that scale
  const float scale = std::max(values.get_cold_white(), values.get_warm_white());
  // Without configured channel temperatures both limits are 0, and there is nothing to convert; dark channels tell
  // nothing
  if (!(mode & ColorCapability::COLD_WARM_WHITE) || !(max_mireds > min_mireds) || !(scale > 0.0f))
    return values.get_color_temperature();
  // Channels from a color temperature, as a call or a move sets them, say that color temperature exactly. Not a
  // number, it converts to nothing: the channels have to tell.
  if (std::isfinite(values.get_color_temperature())) {
    float cold;
    float warm;
    this->color_temperature_to_cwww(values.get_color_temperature(), min_mireds, max_mireds, &cold, &warm, scale);
    if (cold == values.get_cold_white() && warm == values.get_warm_white())
      return values.get_color_temperature();
  }
  // The mix, whatever the scale: the stronger channel counts as full, as the channels of a color temperature have it.
  // It is exactly 1 here, which gamma_correct_lut() keeps, so cold + warm is at least 1.
  const float cold = this->gamma_correct_lut(values.get_cold_white() / scale);
  const float warm = this->gamma_correct_lut(values.get_warm_white() / scale);
  return min_mireds + warm / (cold + warm) * (max_mireds - min_mireds);
}

#ifdef USE_LIGHT_MOVE
LightColorValues LightState::get_shown_values() {
  if (!this->is_transformer_running_())
    return this->current_values;
  return this->transformer_->get_reached_values(this->current_values);
}

#ifdef USE_LIGHT_MOVE_COLOR_TEMPERATURE
void LightState::follow_color_temperature_() {
  const ColorMode mode = this->current_values.get_color_mode();
  // The modes in which a call sets the channels from the color temperature, see LightCall::transform_parameters_()
  if (!(mode & ColorCapability::COLD_WARM_WHITE))
    return;
  auto traits = this->get_traits();
  const float min_mireds = traits.get_min_mireds();
  const float max_mireds = traits.get_max_mireds();
  float cold_white;
  float warm_white;
  // The channels may be set directly, below full: that scale stays, and so does the output
  this->color_temperature_to_cwww(this->current_values.get_color_temperature(), min_mireds, max_mireds, &cold_white,
                                  &warm_white, this->get_channel_scale());
  this->current_values.set_cold_white(cold_white);
  this->current_values.set_warm_white(warm_white);
}
#endif  // USE_LIGHT_MOVE_COLOR_TEMPERATURE
#endif

#ifdef USE_LIGHT_PUBLISH_REASON
void LightState::publish_state() { this->publish_state_(LightPublishReason::LIGHT_PUBLISH_REASON_CALL); }

// Flattened so the listener loop runs inline here, not in the call_all copy the other lists share
__attribute__((flatten)) void LightState::publish_state_(LightPublishReason reason) {
  // A call from a listener publishes with its own reason; the listeners after it see this one again
  const LightPublishReason previous = this->publish_reason_;
  this->publish_reason_ = reason;
  this->remote_values_callback_.call();
#if defined(USE_LIGHT) && defined(USE_CONTROLLER_REGISTRY)
  ControllerRegistry::notify_light_update(this);
#endif
  this->publish_reason_ = previous;
}
#else
// Flattened so the listener loop runs inline here, not in the call_all copy the other lists share
__attribute__((flatten)) void LightState::publish_state() {
  this->remote_values_callback_.call();
#if defined(USE_LIGHT) && defined(USE_CONTROLLER_REGISTRY)
  ControllerRegistry::notify_light_update(this);
#endif
}
#endif

LightOutput *LightState::get_output() const { return this->output_; }

StringRef LightState::get_effect_name() {
  if (this->active_effect_index_ > 0) {
    return this->effects_[this->active_effect_index_ - 1]->get_name();
  }
  return EFFECT_NONE_REF;
}

void LightState::add_remote_values_listener(LightRemoteValuesListener *listener) {
  this->remote_values_callback_.add([listener]() { listener->on_light_remote_values_update(); });
}
void LightState::add_target_state_reached_listener(LightTargetStateReachedListener *listener) {
  this->target_state_reached_callback_.add([listener]() { listener->on_light_target_state_reached(); });
}

void LightState::current_values_as_brightness(float *brightness) {
  this->current_values.as_brightness(brightness);
  *brightness = this->gamma_correct_lut(*brightness);
}
void LightState::current_values_as_rgb(float *red, float *green, float *blue) {
  this->current_values.as_rgb(red, green, blue);
  *red = this->gamma_correct_lut(*red);
  *green = this->gamma_correct_lut(*green);
  *blue = this->gamma_correct_lut(*blue);
}
void LightState::current_values_as_rgbw(float *red, float *green, float *blue, float *white) {
  this->current_values.as_rgbw(red, green, blue, white);
  *red = this->gamma_correct_lut(*red);
  *green = this->gamma_correct_lut(*green);
  *blue = this->gamma_correct_lut(*blue);
  *white = this->gamma_correct_lut(*white);
}
void LightState::current_values_as_rgbww(float *red, float *green, float *blue, float *cold_white, float *warm_white,
                                         ConstantBrightness constant_brightness) {
  this->current_values_as_rgb(red, green, blue);
  this->current_values_as_cwww(cold_white, warm_white, constant_brightness);
}
#ifdef USE_LIGHT_WHITE_RELATIVE_BRIGHTNESS
void LightState::current_values_as_rgbww(float *red, float *green, float *blue, float *cold_white, float *warm_white,
                                         ConstantBrightness constant_brightness, float cold_white_relative_brightness,
                                         float warm_white_relative_brightness) {
  this->current_values_as_rgb(red, green, blue);
  this->current_values_as_cwww(cold_white, warm_white, constant_brightness, cold_white_relative_brightness,
                               warm_white_relative_brightness);
}
#endif
void LightState::current_values_as_rgbct(float *red, float *green, float *blue, float *color_temperature,
                                         float *white_brightness) {
  auto traits = this->get_traits();
  this->current_values.as_rgbct(traits.get_min_mireds(), traits.get_max_mireds(), red, green, blue, color_temperature,
                                white_brightness);
  *red = this->gamma_correct_lut(*red);
  *green = this->gamma_correct_lut(*green);
  *blue = this->gamma_correct_lut(*blue);
  *white_brightness = this->gamma_correct_lut(*white_brightness);
}
#ifdef USE_LIGHT_WHITE_RELATIVE_BRIGHTNESS
void LightState::current_values_as_cwww(float *cold_white, float *warm_white, ConstantBrightness constant_brightness) {
  this->current_values_as_cwww(cold_white, warm_white, constant_brightness, 1.0f, 1.0f);
}
void LightState::current_values_as_cwww(float *cold_white, float *warm_white, ConstantBrightness constant_brightness,
                                        float cold_white_relative_brightness, float warm_white_relative_brightness) {
#else
void LightState::current_values_as_cwww(float *cold_white, float *warm_white, ConstantBrightness constant_brightness) {
#endif
  if (constant_brightness == ConstantBrightness::CONSTANT_BRIGHTNESS_DISABLED) {
#ifdef USE_LIGHT_WHITE_RELATIVE_BRIGHTNESS
    // Split the light, not the output: each channel's level is its light share over its relative brightness, then
    // scaled so the stronger-needed channel keeps the level above. The ratio does not commute with gamma, so the
    // shares are the gamma-corrected linear fractions, as below. Both relative brightnesses 1.0 leave it unchanged.
    if ((cold_white_relative_brightness != 1.0f || warm_white_relative_brightness != 1.0f) &&
        (this->current_values.get_color_mode() & ColorCapability::COLD_WARM_WHITE)) {
      const float cw_share = this->gamma_correct_lut(this->current_values.get_cold_white());
      const float ww_share = this->gamma_correct_lut(this->current_values.get_warm_white());
      const float drive =
          std::max(cw_share / cold_white_relative_brightness, ww_share / warm_white_relative_brightness);
      const float scale = drive > 0 ? std::max(cw_share, ww_share) / drive : 1.0f;
      // The brightness is gamma-corrected on its own: the quantised table at its low end is not lut(a) * lut(b), so
      // lut(brightness * share) would boost one channel far more than the other there.
      const float level =
          this->gamma_correct_lut(this->current_values.get_state() * this->current_values.get_brightness());
      *cold_white = level * cw_share * scale / cold_white_relative_brightness;
      *warm_white = level * ww_share * scale / warm_white_relative_brightness;
      return;
    }
#endif
    // Without constant_brightness, gamma commutes with simple multiplication:
    //   gamma(white_level * cw) = gamma(white_level) * gamma(cw)
    // (since gamma(a*b) = (a*b)^g = a^g * b^g = gamma(a) * gamma(b))
    // so applying gamma after is mathematically equivalent and simpler.
    this->current_values.as_cwww(cold_white, warm_white, false);
    *cold_white = this->gamma_correct_lut(*cold_white);
    *warm_white = this->gamma_correct_lut(*warm_white);
    return;
  }

  // For constant_brightness mode, gamma MUST be applied to the individual
  // channel values BEFORE the balancing formula (max/sum ratio), not after.
  //
  // Why: The cold_white_ and warm_white_ values stored in LightColorValues
  // are gamma-uncorrected (see transform_parameters_() which applies
  // gamma_uncorrect to the linear CW/WW fractions derived from color
  // temperature). Applying gamma_correct here recovers the original linear
  // fractions, which the constant_brightness formula then uses to distribute
  // power evenly. The max/sum formula ensures cold+warm PWM output sums to
  // a constant, keeping total power (and perceived brightness) the same
  // across all color temperatures.
  //
  // Applying gamma AFTER the formula would be incorrect because gamma is
  // nonlinear: gamma(a/b) != gamma(a)/gamma(b), so the carefully balanced
  // ratio would be distorted, causing a severe brightness dip at mid-range
  // color temperatures. color_temperature_priority balances the same linear
  // fractions and only scales the result, so the same holds there.
  const auto &v = this->current_values;
  if (!(v.get_color_mode() & ColorCapability::COLD_WARM_WHITE)) {
    *cold_white = *warm_white = 0;
    return;
  }

  const float cw_level = this->gamma_correct_lut(v.get_cold_white());
  const float ww_level = this->gamma_correct_lut(v.get_warm_white());
  const float white_level = this->gamma_correct_lut(v.get_state() * v.get_brightness());
  const float sum = cw_level > 0 || ww_level > 0 ? cw_level + ww_level : 1;  // Don't divide by zero.
  float level = white_level * std::max(cw_level, ww_level);
#ifdef USE_LIGHT_COLOR_TEMPERATURE_PRIORITY
  if (constant_brightness == ConstantBrightness::CONSTANT_BRIGHTNESS_COLOR_TEMPERATURE_PRIORITY)
    level *= 2.0f;  // full brightness drives both channels fully where they balance
#endif
  *cold_white = level * cw_level / sum;
  *warm_white = level * ww_level / sum;
#ifdef USE_LIGHT_WHITE_RELATIVE_BRIGHTNESS
  // The levels above split the light; each channel's level is its light over its relative brightness.
  // Picked per write, as a lambda may switch the mode at runtime.
#ifdef USE_LIGHT_COLOR_TEMPERATURE_PRIORITY
  const float light =
      constant_brightness == ConstantBrightness::CONSTANT_BRIGHTNESS_COLOR_TEMPERATURE_PRIORITY
          ? (cold_white_relative_brightness + warm_white_relative_brightness) * 0.5f  // the level is doubled above
          : std::min(cold_white_relative_brightness, warm_white_relative_brightness);
#else
  const float light = std::min(cold_white_relative_brightness, warm_white_relative_brightness);
#endif
  *cold_white *= light / cold_white_relative_brightness;
  *warm_white *= light / warm_white_relative_brightness;
#endif
#ifdef USE_LIGHT_COLOR_TEMPERATURE_PRIORITY
  const float peak = std::max(*cold_white, *warm_white);
  if (peak > 1.0f) {  // the color temperature wins: scale both down, keeping their ratio
    *cold_white /= peak;
    *warm_white /= peak;
  }
#endif
}
void LightState::current_values_as_ct(float *color_temperature, float *white_brightness) {
  auto traits = this->get_traits();
  this->current_values.as_ct(traits.get_min_mireds(), traits.get_max_mireds(), color_temperature, white_brightness);
  *white_brightness = this->gamma_correct_lut(*white_brightness);
}

float LightState::get_gamma_correct() const {
#ifdef USE_LIGHT_GAMMA_LUT
  if (this->gamma_table_ != nullptr)
    return progmem_read_uint16(&this->gamma_table_->gamma_x100) * 0.01f;
#endif  // USE_LIGHT_GAMMA_LUT
  return 0.0f;
}

#ifdef USE_LIGHT_GAMMA_LUT
float LightState::gamma_correct_lut(float value) const {
  if (value <= 0.0f)
    return 0.0f;
  if (value >= 1.0f)
    return 1.0f;
  if (this->gamma_table_ == nullptr)
    return value;
  float scaled = value * 255.0f;
  auto idx = static_cast<uint8_t>(scaled);
  if (idx >= 255)
    return progmem_read_uint16(&this->gamma_table_->lut[255]) / 65535.0f;
  float frac = scaled - idx;
  float a = progmem_read_uint16(&this->gamma_table_->lut[idx]);
  float b = progmem_read_uint16(&this->gamma_table_->lut[idx + 1]);
  return (a + frac * (b - a)) / 65535.0f;
}
float LightState::gamma_uncorrect_lut(float value) const {
  if (value <= 0.0f)
    return 0.0f;
  if (value >= 1.0f)
    return 1.0f;
  if (this->gamma_table_ == nullptr)
    return value;
  uint16_t target = static_cast<uint16_t>(value * 65535.0f);
  uint8_t lo = gamma_table_reverse_search(this->gamma_table_->lut, target);
  if (lo >= 255)
    return 1.0f;
  // Interpolate between lo and lo+1
  uint16_t a = progmem_read_uint16(&this->gamma_table_->lut[lo]);
  uint16_t b = progmem_read_uint16(&this->gamma_table_->lut[lo + 1]);
  if (b == a)
    return lo / 255.0f;
  float frac = static_cast<float>(target - a) / static_cast<float>(b - a);
  return (lo + frac) / 255.0f;
}
#endif  // USE_LIGHT_GAMMA_LUT

void LightState::start_effect_(uint32_t effect_index) {
  this->stop_effect_();
#ifdef USE_LIGHT_EFFECTS
  if (effect_index == 0)
    return;

  this->active_effect_index_ = static_cast<uint16_t>(effect_index);
  auto *effect = this->get_active_effect_();
  effect->start_internal();
  // Enable loop while effect is active
  this->enable_loop();
#endif
}
LightEffect *LightState::get_active_effect_() {
  if (this->active_effect_index_ == 0) {
    return nullptr;
  } else {
    return this->effects_[this->active_effect_index_ - 1];
  }
}
void LightState::stop_effect_() {
  auto *effect = this->get_active_effect_();
  if (effect != nullptr) {
    effect->stop();
  }
#ifdef USE_LIGHT_EFFECTS
  this->active_effect_index_ = 0;
#endif
  // Disable loop if idle (no effect and no transformer)
  this->disable_loop_if_idle_();
}

#ifdef USE_LIGHT_BRIGHTNESS
#ifdef USE_LIGHT_MOVE
void LightState::start_transition_(const LightColorValues &target, uint32_t length, bool set_remote_values,
                                   LightMoveKind move) {
  const bool moving = move != LightMoveKind::LIGHT_MOVE_KIND_NONE;
  this->move_ = move;
  // A light that was never on has no mode yet; a change from UNKNOWN would fade through off, and be published
  if (moving && this->current_values.get_color_mode() == ColorMode::UNKNOWN)
    this->current_values.set_color_mode(target.get_color_mode());
  // A strip's own transition leaves current_values at its start; a move call sets current_values itself
  const LightColorValues start = moving ? this->current_values : this->get_shown_values();
  if (moving) {
    // Not the output's default, which eases and on a strip leaves current_values behind
    this->transformer_ = make_unique<LightTransitionTransformer>(true);
  } else if (this->transformer_ == nullptr || !this->transformer_->can_reuse()) {
    this->transformer_ = this->output_->create_default_transition();
  }
  this->transformer_->setup(start, target, length);
#else
void LightState::start_transition_(const LightColorValues &target, uint32_t length, bool set_remote_values) {
  if (this->transformer_ == nullptr || !this->transformer_->can_reuse()) {
    this->transformer_ = this->output_->create_default_transition();
  }
  this->transformer_->setup(this->current_values, target, length);
#endif
  this->transformer_running_ = true;
#ifdef USE_LIGHT_CALLER_ID
  this->transformer_caller_id_ = this->call_caller_id_;
#endif
  this->set_transformer_remote_values_(target, set_remote_values);
  // Enable loop while transition is active
  this->enable_loop();
}

void LightState::end_transformer_() {
  this->transformer_running_ = false;
  if (this->transformer_ != nullptr && !this->transformer_->can_reuse()) {
    this->transformer_.reset();
  }
}
#endif  // USE_LIGHT_BRIGHTNESS

void LightState::start_flash_(const LightColorValues &target, uint32_t length, bool set_remote_values) {
  LightColorValues end_colors = this->remote_values;
  // If starting a flash if one is already happening, set end values to end values of current flash
  // Hacky but works
  if (this->is_transformer_running_())
    end_colors = this->transformer_->get_start_values();

  // A kept transition is freed here and created again by the next transition
  this->transformer_ = make_unique<LightFlashTransformer>(*this);
#ifdef USE_LIGHT_CALLER_ID
  this->transformer_caller_id_ = this->call_caller_id_;
#endif
#ifdef USE_LIGHT_BRIGHTNESS
  this->transformer_running_ = true;
#endif
#ifdef USE_LIGHT_MOVE
  this->move_ = LightMoveKind::LIGHT_MOVE_KIND_NONE;
#endif
  this->transformer_->setup(end_colors, target, length);
  this->set_transformer_remote_values_(target, set_remote_values);
  // Enable loop while flash is active
  this->enable_loop();
}

void LightState::set_immediately_(const LightColorValues &target, bool set_remote_values) {
  this->is_transformer_active_ = false;
  this->end_transformer_();
#ifdef USE_LIGHT_MOVE
  this->move_ = LightMoveKind::LIGHT_MOVE_KIND_NONE;
#endif
#ifdef USE_LIGHT_TRANSITION_PUBLISH_INTERVAL
  this->transition_publish_enabled_ = false;
#endif
  this->current_values = target;
  if (set_remote_values) {
    this->remote_values = target;
  }
  this->output_->update_state(this);
  this->schedule_write_();
}

void LightState::disable_loop_if_idle_() {
  // Only disable loop if both transformer and effect are inactive, and no pending writes
  if (!this->is_transformer_running_() && this->get_active_effect_() == nullptr && !this->next_write_) {
    this->disable_loop();
  }
}

#ifdef USE_LIGHT_TRANSITION_PUBLISH_INTERVAL
void LightState::set_transformer_remote_values_(const LightColorValues &target, bool set_remote_values) {
  this->transition_publish_enabled_ = set_remote_values && this->transition_state_publish_interval_ > 0;
  if (this->transition_publish_enabled_) {
    this->last_transition_state_publish_ = App.get_loop_component_start_time();
  }
  if (set_remote_values) {
    this->remote_values = target;
  }
}
#endif

#ifdef USE_LIGHT_PREFERENCES
void LightState::save_remote_values_() {
  if (!this->save_enabled_)
    return;
  LightStateRTCState saved;
  saved.color_mode = this->remote_values.get_color_mode();
  // Always the real on/off status (RESTORE_AND_ON/OFF used to persist a hardcoded
  // true/false here instead; harmless, since those modes force `state` again on
  // every load regardless of what was saved -- see _legacy_restore_statements).
  saved.state = this->remote_values.is_on();
  saved.brightness = this->remote_values.get_brightness();
  saved.color_brightness = this->remote_values.get_color_brightness();
  saved.red = this->remote_values.get_red();
  saved.green = this->remote_values.get_green();
  saved.blue = this->remote_values.get_blue();
  saved.white = this->remote_values.get_white();
  saved.color_temp = this->remote_values.get_color_temperature();
  saved.cold_white = this->remote_values.get_cold_white();
  saved.warm_white = this->remote_values.get_warm_white();
  saved.effect = static_cast<uint32_t>(this->active_effect_index_);  // the saved layout stays uint32_t
  this->rtc_.save(&saved);
}
#endif

}  // namespace esphome::light
