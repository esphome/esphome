#include "addressable_light.h"
#include "esphome/core/log.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace esphome::light {

ESPHOME_LOG_TAG(TAG, "light.addressable");

#ifdef USE_LIGHT_POWER_ESTIMATION
float AddressableLightState::get_estimated_current_ma() const {
  return static_cast<const AddressableLight *>(this->output_)->get_estimated_current_ma();
}

void AddressableLightState::loop() {
  this->apply_effect_and_transformer_();
  this->limit_and_write_();
}

void AddressableLightState::limit_and_write_() {
  if (this->next_write_)
    static_cast<AddressableLight *>(this->output_)->limit_power_();
  this->write_if_pending_();
}

float AddressableLight::get_estimated_current_ma() const {
  return this->power_estimation_ == nullptr ? NAN : this->frame_ma_();
}

// Idle draw plus the weighted levels in the buffer
float AddressableLight::frame_ma_(float *slack_ma) const {
  uint32_t sums[4]{};
  uint32_t lit[4]{};
  const int32_t count = this->size();
  for (int32_t i = 0; i < count; i++) {
    const Color raw_color = this->get(i).get_raw();
    const uint8_t levels[4] = {raw_color.r, raw_color.g, raw_color.b, raw_color.w};
    for (size_t channel = 0; channel < 4; channel++) {
      sums[channel] += levels[channel];
      lit[channel] += levels[channel] != 0;
    }
  }
  if (slack_ma != nullptr) {
    const auto &power = *this->power_estimation_;
    *slack_ma = 0.0f;
    for (size_t channel = 0; channel < 4; channel++)
      *slack_ma += lit[channel] * power.ma_per_level[channel];
  }
  return this->draw_ma_(sums);
}

float AddressableLight::draw_ma_(const uint32_t sums[4]) const {
  const auto &power = *this->power_estimation_;
  float ma = power.idle_ma;
  for (size_t channel = 0; channel < 4; channel++)
    ma += sums[channel] * power.ma_per_level[channel];
  return ma;
}

void AddressableLight::setup_power_budget_() {
  auto &power = *this->power_estimation_;
  power.idle_ma = this->size() * power.idle_ma_per_led;
  power.last_frame_ma = NAN;
  if (std::isnan(power.max_current_ma))
    return;
  power.budget_ma = power.max_current_ma - power.idle_ma;
  if (power.budget_ma <= 0.0f) {
    ESP_LOGW(TAG, "max_current_ma %.0f leaves nothing for the pixels after the idle draw of %.0f mA",
             power.max_current_ma, power.idle_ma);
  }
}

// Rounded up on the way down so a lit channel stays lit, down on the way up so a level does not creep
static uint8_t rescale_level(uint8_t level, uint8_t scale, uint8_t previous) {
  if (level == 0)
    return 0;
  const uint32_t scaled = static_cast<uint32_t>(level) * scale;
  const uint32_t moved = scale < previous ? (scaled + previous - 1) / previous : scaled / previous;
  // A level written past the scale in force (set_raw, a partition over another strip) must not wrap
  return std::clamp<uint32_t>(moved, 1, 255);
}

// The frame is moved to the new scale before it goes out, so every write path is limited
void AddressableLight::limit_power_() {
  auto *power = this->power_estimation_;
  if (power == nullptr || std::isnan(power->budget_ma))
    return;
  // A frame the last pass already left in the buffer, as a driver retry sends, is not limited again: its
  // levels were rounded up on the way down and read as a hair over budget, which would walk the scale down
  float slack_ma;
  const float frame_ma = this->frame_ma_(&slack_ma);
  if (frame_ma == power->last_frame_ma)
    return;
  power->last_frame_ma = frame_ma;
  // The stored levels already carry the limit in force; the scale comes from the draw the frame asked for
  const uint8_t previous = this->correction_.get_power_brightness();
  const float intended_ma = (frame_ma - power->idle_ma) * 255.0f / previous;
  // Never 0, which would black the strip out and swing the next estimate back to full
  const uint8_t scale = intended_ma <= power->budget_ma
                            ? 255
                            : static_cast<uint8_t>(std::max(power->budget_ma / intended_ma * 255.0f, 1.0f));
  if (scale == previous)
    return;
  // Below full scale the levels were rounded up on the way down, so a frame can read as over budget by up
  // to one level per lit channel. A drop the frame does not need once that is taken off would only move the
  // scale under levels that stay where they are, and inflate what they read back as
  if (previous < 255 && scale < previous && frame_ma - power->idle_ma - slack_ma <= power->budget_ma)
    return;
  this->correction_.set_power_brightness(scale);
  // One divide per level instead of one per channel; ESP8266 has no hardware divide
  uint8_t map[256];
  for (size_t level = 0; level < 256; level++)
    map[level] = rescale_level(level, scale, previous);
  uint32_t sums[4]{};
  for (auto view : *this) {
    const Color raw_color = view.get_raw();
    const uint8_t r = map[raw_color.r], g = map[raw_color.g], b = map[raw_color.b], w = map[raw_color.w];
    view.set_raw(Color{r, g, b, w});
    sums[0] += r;
    sums[1] += g;
    sums[2] += b;
    sums[3] += w;
  }
  power->last_frame_ma = this->draw_ma_(sums);
}

#endif

void AddressableLight::call_setup() {
  this->setup();
#ifdef USE_LIGHT_POWER_ESTIMATION
  if (this->power_estimation_ != nullptr)
    this->setup_power_budget_();
#endif

#ifdef ESPHOME_LOG_HAS_VERY_VERBOSE
  this->set_interval(5000, [this]() {
    const char *name = this->state_parent_ == nullptr ? "" : LOG_STR_ARG(this->state_parent_->get_log_name());
    ESP_LOGVV(TAG, "Addressable Light '%s' (effect_active=%s)", name, YESNO(this->effect_active_));
    for (int i = 0; i < this->size(); i++) {
      const Color raw_color = this->get(i).get_raw();
      ESP_LOGVV(TAG, "  [%2d] Color: R=%3u G=%3u B=%3u W=%3u", i, raw_color.r, raw_color.g, raw_color.b, raw_color.w);
    }
    ESP_LOGVV(TAG, " ");
  });
#endif
}

std::unique_ptr<LightTransformer> AddressableLight::create_default_transition() {
  return make_unique<DefaultAddressableLightTransformer>(*this);
}

Color color_from_light_color_values(LightColorValues val) {
  auto r = to_uint8_scale(val.get_color_brightness() * val.get_red());
  auto g = to_uint8_scale(val.get_color_brightness() * val.get_green());
  auto b = to_uint8_scale(val.get_color_brightness() * val.get_blue());
  // White keeps its default of 100% in RGB mode, where it must not count as the strongest channel
  uint8_t w = val.get_color_mode() == ColorMode::RGB ? 0 : to_uint8_scale(val.get_white());
  return Color(r, g, b, w);
}

void AddressableLight::update_state(LightState *state) {
  auto val = state->current_values;
  auto max_brightness = to_uint8_scale(val.get_brightness() * val.get_state());
  this->correction_.set_local_brightness(max_brightness);

  if (this->is_effect_active())
    return;

  // don't use LightState helper, gamma correction+brightness is handled by ESPColorView
  this->all() = color_from_light_color_values(val);
  this->schedule_show();
}

void AddressableLightTransformer::start() {
  this->last_transition_progress_ = 0.0f;

  // Uniformity scan is deferred to the first apply() call. start() can run before the underlying
  // LED output's setup() has allocated its frame buffer (e.g. on_boot at priority > HARDWARE
  // triggering a transition), and reading through ESPColorView would deref a null buffer.
  this->uniform_start_scanned_ = false;
  this->uniform_start_is_uniform_ = false;
#ifdef USE_LIGHT_MOVE
  this->applied_values_ = false;
#endif

  // don't try to transition over running effects.
  if (this->light_.is_effect_active())
    return;

  auto end_values = this->target_values_;
  this->target_color_ = color_from_light_color_values(end_values);

  // our transition will handle brightness, disable brightness in correction.
  this->light_.correction_.set_local_brightness(255);
  this->target_color_ *= to_uint8_scale(end_values.get_brightness() * end_values.get_state());
}

inline constexpr uint8_t subtract_scaled_difference(uint8_t a, uint8_t b, int32_t scale) {
  return uint8_t(int32_t(a) - (((int32_t(a) - int32_t(b)) * scale) / 256));
}

#ifdef USE_LIGHT_MOVE
LightColorValues AddressableLightTransformer::get_reached_values(const LightColorValues &current) {
  if (this->light_.is_effect_active() || this->applied_values_)
    return current;  // apply() returned the values
  // Nothing drawn yet
  if (!this->uniform_start_scanned_)
    return this->start_values_;
  // apply() fades on from dark and off to dark
  LightColorValues start = this->start_values_;
  LightColorValues end = this->target_values_;
  if (!start.is_on() && end.is_on()) {
    start = end;
    start.set_brightness(0.0f);
  } else if (start.is_on() && !end.is_on()) {
    end = start;
    end.set_brightness(0.0f);
  }
  // The last frame written, not the clock: a delayed strip update shows less
  const float progress = this->last_transition_progress_;
  LightColorValues reached = LightColorValues::lerp(start, end, progress);
  const float brightness = reached.get_brightness();
  if (brightness <= 0.0f)
    return reached;
  // apply() fades the levels drawn, brightness included; lerp() fades each factor, and their product is another level.
  // Whatever the color mode, as color_from_light_color_values() draws them
  const float from = start.get_state() * start.get_brightness();
  const float to = end.get_state() * end.get_brightness();
  // Not std::lerp: its NaN and infinity handling costs flash, and these values are finite
  auto fade = [&](float a, float b) {
    const float s = from * a;
    return (s + progress * (to * b - s)) / brightness;
  };
  // Averaged by brightness, so halfway between two colors the dip stays in RGB: a move holds the color brightness
  const float start_color = start.get_color_brightness();
  const float end_color = end.get_color_brightness();
  const float color_brightness = fade(start_color, end_color);
  reached.set_color_brightness(color_brightness);
  if (color_brightness > 0.0f) {
    reached.set_red(fade(start_color * start.get_red(), end_color * end.get_red()) / color_brightness);
    reached.set_green(fade(start_color * start.get_green(), end_color * end.get_green()) / color_brightness);
    reached.set_blue(fade(start_color * start.get_blue(), end_color * end.get_blue()) / color_brightness);
  }
  if (reached.get_color_mode() != ColorMode::RGB) {
    reached.set_white(fade(start.get_color_mode() == ColorMode::RGB ? 0.0f : start.get_white(), end.get_white()));
  }
  return reached;
}
#endif

optional<LightColorValues> AddressableLightTransformer::apply() {
  float smoothed_progress = LightTransformer::smoothed_progress(this->get_progress_());

  // When running an output-buffer modifying effect, don't try to transition individual LEDs, but instead just fade the
  // LightColorValues. write_state() then picks up the change in brightness, and the color change is picked up by the
  // effects which respect it.
  const bool effect_active = this->light_.is_effect_active();
#ifdef USE_LIGHT_MOVE
  // Kept for get_reached_values(): the effect may have stopped since
  this->applied_values_ = effect_active;
#endif
  if (effect_active)
    return LightColorValues::lerp(this->get_start_values(), this->get_target_values(), smoothed_progress);

  // Use a specialized transition for addressable lights: instead of using a unified transition for
  // all LEDs, we use the current state of each LED as the start.

  // We can't use a direct lerp smoothing here though - that would require creating a copy of the original
  // state of each LED at the start of the transition. Instead, we "fake" the look of lerp by calculating
  // the delta between the current state and the target state, assuming that the delta represents the rest
  // of the transition that was to be applied as of the previous transition step, and scaling the delta for
  // what should be left after the current transition step. In this manner, the delta decays to zero as the
  // transition progresses.
  //
  // Here's an example of how the algorithm progresses in discrete steps:
  //
  // At time = 0.00, 0% complete, 100% remaining, 100% will remain after this step, so the scale is 100% / 100% = 100%.
  // At time = 0.10, 0% complete, 100% remaining, 90% will remain after this step, so the scale is 90% / 100% = 90%.
  // At time = 0.20, 10% complete, 90% remaining, 80% will remain after this step, so the scale is 80% / 90% = 88.9%.
  // At time = 0.50, 20% complete, 80% remaining, 50% will remain after this step, so the scale is 50% / 80% = 62.5%.
  // At time = 0.90, 50% complete, 50% remaining, 10% will remain after this step, so the scale is 10% / 50% = 20%.
  // At time = 0.91, 90% complete, 10% remaining, 9% will remain after this step, so the scale is 9% / 10% = 90%.
  // At time = 1.00, 91% complete, 9% remaining, 0% will remain after this step, so the scale is 0% / 9% = 0%.
  //
  // Because the color values are quantized to 8 bit resolution after each step, the transition may appear
  // non-linear when applying small deltas.

  if (smoothed_progress > this->last_transition_progress_ && this->last_transition_progress_ < 1.f) {
    // Lazy uniformity scan: deferred from start() so the LED output's setup() has run and the
    // frame buffer is valid. When every LED already has the same color (the common case: plain
    // turn_on/turn_off on a uniform strip), interpolate math-only against a single start color.
    // Avoiding the per-step read-back through the 8-bit stored byte prevents gamma round-trip
    // quantization from stalling the fade at low values (e.g. gamma 2.8 pre-gamma values <27
    // round to stored 0, freezing progress).
    if (!this->uniform_start_scanned_) {
      this->uniform_start_scanned_ = true;
      if (this->light_.size() > 0) {
        Color first = this->light_[0].get();
        bool uniform = true;
        for (int32_t i = 1; i < this->light_.size(); i++) {
          if (this->light_[i].get() != first) {
            uniform = false;
            break;
          }
        }
        if (uniform) {
          this->uniform_start_color_ = first;
          this->uniform_start_is_uniform_ = true;
        }
      }
    }
    if (this->uniform_start_is_uniform_) {
      // All LEDs started at the same color: compute the interpolated value once and write it to
      // every LED. No read-back, so each LED's stored byte advances through every gamma threshold
      // as smoothed_progress crosses it, instead of stalling at 0 for low pre-gamma values.
      //
      // Trade-off: any mid-transition writes to individual LEDs (e.g. from a user lambda) will be
      // overwritten on the next apply() here. The fallback path below would have respected them
      // via its read-back. Concurrent per-LED mutation during a transition isn't a pattern we
      // support, so this is acceptable.
      // lerp(start, target, progress) via existing helper: target - (target-start)*(1-progress).
      const Color &start = this->uniform_start_color_;
      int32_t remaining = int32_t(256.f * (1.f - smoothed_progress));
      uint8_t r = subtract_scaled_difference(this->target_color_.red, start.red, remaining);
      uint8_t g = subtract_scaled_difference(this->target_color_.green, start.green, remaining);
      uint8_t b = subtract_scaled_difference(this->target_color_.blue, start.blue, remaining);
      uint8_t w = subtract_scaled_difference(this->target_color_.white, start.white, remaining);
      for (auto led : this->light_) {
        led.set(Color{r, g, b, w});
      }
    } else {
      int32_t scale =
          int32_t(256.f * std::max((1.f - smoothed_progress) / (1.f - this->last_transition_progress_), 0.f));
      for (auto led : this->light_) {
        const Color color = led.get();
        led.set(Color{subtract_scaled_difference(this->target_color_.red, color.red, scale),
                      subtract_scaled_difference(this->target_color_.green, color.green, scale),
                      subtract_scaled_difference(this->target_color_.blue, color.blue, scale),
                      subtract_scaled_difference(this->target_color_.white, color.white, scale)});
      }
    }
    this->last_transition_progress_ = smoothed_progress;
    this->light_.schedule_show();
  }

  return {};
}

}  // namespace esphome::light
