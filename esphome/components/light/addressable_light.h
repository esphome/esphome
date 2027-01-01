#pragma once

#include "channel_colors.h"
#include "esp_color_correction.h"
#include "esp_color_view.h"
#include "esp_range_view.h"
#include "esphome/core/color.h"
#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "light_output.h"
#include "light_state.h"
#include "light_transformer.h"

#include <cmath>
#include <cstddef>
#include <cstdint>

#ifdef USE_POWER_SUPPLY
#include "esphome/components/power_supply/power_supply.h"
#endif

namespace esphome::light {

/// Convert the color information from a `LightColorValues` object to a `Color` object (does not apply brightness).
Color color_from_light_color_values(LightColorValues val);

/// Use a custom state class for addressable lights, to allow type system to discriminate between addressable and
/// non-addressable lights.
class AddressableLightState final : public LightState {
  using LightState::LightState;

 public:
#ifdef USE_LIGHT_POWER_ESTIMATION
  float get_estimated_current_ma() const;
  void loop() override;

 protected:
#ifdef USE_LIGHT_WRITE_ON_SETUP
  void write_start_up_state() override { this->limit_and_write_(); }
#endif
  void limit_and_write_();
#endif
};

#ifdef USE_LIGHT_POWER_ESTIMATION
// Static storage from codegen, only for a strip with power_estimation configured
struct PowerEstimation {
  float ma_per_level[4];
  float idle_ma_per_led;
  float max_current_ma{NAN};
  // Set by call_setup() once size() is known; the budget is what is left for the pixels, NAN for no limit
  float idle_ma{0.0f};
  float budget_ma{NAN};
  // The draw the last pass left in the buffer; a pass that sees it again has nothing new to limit
  float last_frame_ma{NAN};
};
#endif

class AddressableLight : public LightOutput, public Component {
 public:
  virtual int32_t size() const = 0;
  ESPColorView operator[](int32_t index) const { return ESPColorView(this->accessor_, this->interpret_index_(index)); }
  inline ESPColorView get(int32_t index) const { return (*this)[index]; }
  virtual void clear_effect_data() = 0;
  ESPRangeView range(int32_t from, int32_t to) {
    return ESPRangeView(this->accessor_, this->interpret_index_(from), this->interpret_index_(to));
  }
  ESPRangeView all() { return ESPRangeView(this->accessor_, 0, this->size()); }
  ESPRangeIterator begin() { return this->all().begin(); }
  ESPRangeIterator end() { return this->all().end(); }
  void shift_left(int32_t amnt) {
    if (amnt < 0) {
      this->shift_right(-amnt);
      return;
    }
    if (amnt > this->size())
      amnt = this->size();
    this->range(0, -amnt) = this->range(amnt, this->size());
  }
  void shift_right(int32_t amnt) {
    if (amnt < 0) {
      this->shift_left(-amnt);
      return;
    }
    if (amnt > this->size())
      amnt = this->size();
    this->range(amnt, this->size()) = this->range(0, -amnt);
  }
  // Indicates whether an effect that directly updates the output buffer is active to prevent overwriting
  bool is_effect_active() const { return this->effect_active_; }
  void set_effect_active(bool effect_active) { this->effect_active_ = effect_active; }
  std::unique_ptr<LightTransformer> create_default_transition() override;
  void set_correction(float red, float green, float blue, float white = 1.0f) {
    this->correction_.set_max_brightness(
        Color(to_uint8_scale(red), to_uint8_scale(green), to_uint8_scale(blue), to_uint8_scale(white)));
  }
#ifdef USE_LIGHT_POWER_ESTIMATION
  // Per-channel draw at full level and idle draw per LED
  void set_power_estimation(PowerEstimation *storage, float ma_red, float ma_green, float ma_blue, float ma_white,
                            float idle_ma_per_led) {
    this->power_estimation_ = storage;
    storage->ma_per_level[0] = ma_red / 255.0f;
    storage->ma_per_level[1] = ma_green / 255.0f;
    storage->ma_per_level[2] = ma_blue / 255.0f;
    storage->ma_per_level[3] = ma_white / 255.0f;
    storage->idle_ma_per_led = idle_ma_per_led;
  }
  // Called after set_power_estimation()
  void set_max_current_ma(float max_current_ma) { this->power_estimation_->max_current_ma = max_current_ma; }
  // The draw of the frame in the buffer, NAN without power_estimation
  float get_estimated_current_ma() const;
#endif
  void setup_state(LightState *state) override {
#ifdef USE_LIGHT_GAMMA_LUT
    this->correction_.set_gamma_table(state->get_gamma_table());
#endif
    this->state_parent_ = state;
  }
  void update_state(LightState *state) override;
  void schedule_show() { this->state_parent_->schedule_write_(); }

#ifdef USE_POWER_SUPPLY
  void set_power_supply(power_supply::PowerSupply *power_supply) { this->power_.set_parent(power_supply); }
#endif

  void call_setup() override;

 protected:
  friend class AddressableLightTransformer;

  inline int32_t interpret_index_(int32_t index) const { return index < 0 ? this->size() + index : index; }

  void mark_shown_() {
#ifdef USE_POWER_SUPPLY
    for (const auto &view : *this) {
      if (view.get_raw().is_on()) {
        this->power_.request();
        return;
      }
    }
    this->power_.unrequest();
#endif
  }
  // Queues the frame for the next loop and returns true until interval_us has passed since last_us
  bool throttle_show_(uint32_t now_us, uint32_t last_us, uint32_t interval_us) {
    if (now_us - last_us >= interval_us)
      return false;
    this->schedule_show();
    return true;
  }

#ifdef USE_LIGHT_POWER_ESTIMATION
  friend class AddressableLightState;
  // Run by the light state before each frame goes out
  void limit_power_();
  void setup_power_budget_();
  // slack_ma, when asked for, is one level's draw for every lit channel: the most the round-up on the way
  // down can have added to the frame
  float frame_ma_(float *slack_ma = nullptr) const;
  float draw_ma_(const uint32_t sums[4]) const;
#endif

  ESPColorAccessor *accessor_{&NullColorAccessor::instance};
  ESPColorCorrection correction_{};
  LightState *state_parent_{nullptr};
#ifdef USE_LIGHT_POWER_ESTIMATION
  PowerEstimation *power_estimation_{nullptr};
#endif
#ifdef USE_POWER_SUPPLY
  power_supply::PowerSupplyRequester power_;
#endif
  bool effect_active_{false};
};

/// Base for a strip driver that keeps `num_leds_` LEDs in a color corrected buffer described by its ChannelColors.
/// The driver points `accessor_` at `internal_accessor_` once the buffer is ready.
class BufferedAddressableLight : public AddressableLight {
 public:
  int32_t size() const override { return this->num_leds_; }
  LightTraits get_traits() override { return this->internal_accessor_.channel_colors.traits(); }
  void clear_effect_data() override { this->internal_accessor_.clear_effect_data(this->num_leds_); }

 protected:
  /// The LED count and channel order are fixed, so code generation passes them to the driver's constructor.
  BufferedAddressableLight(ChannelColors channel_colors, uint16_t num_leds)
      : num_leds_(num_leds), internal_accessor_(nullptr, nullptr, channel_colors, &this->correction_) {}
  /// For a driver that sets `num_leds_` itself before setup() and stores RGB in this order, like fastled.
  BufferedAddressableLight() : num_leds_(0), internal_accessor_(nullptr, nullptr, {0, 1, 2}, &this->correction_) {}

  /// The color data of all LEDs, without the effect data.
  size_t get_buffer_size_() const { return this->num_leds_ * this->internal_accessor_.channel_colors.bytes_per_led(); }

  // Ahead of the accessor so it can sit in the tail padding of AddressableLight
  uint16_t num_leds_;
  CorrectedBufferColorAccessor internal_accessor_;
};

class AddressableLightTransformer : public LightTransformer {
 public:
  AddressableLightTransformer(AddressableLight &light) : light_(light) {}

  void start() override;
  optional<LightColorValues> apply() override;
#ifdef USE_LIGHT_MOVE
  LightColorValues get_reached_values(const LightColorValues &current) override;
#endif

 protected:
  AddressableLight &light_;
  float last_transition_progress_{0.0f};
  Color target_color_{};
  Color uniform_start_color_{};
  bool uniform_start_scanned_{false};
  bool uniform_start_is_uniform_{false};
#ifdef USE_LIGHT_MOVE
  bool applied_values_{false};  // the last apply() returned values instead of drawing
#endif
};

/// The transition AddressableLight creates by default, kept by LightState for the next transition.
/// Subclasses of AddressableLightTransformer are not reused, so their own state starts fresh each time.
class DefaultAddressableLightTransformer final : public AddressableLightTransformer {
 public:
  using AddressableLightTransformer::AddressableLightTransformer;
#ifdef USE_LIGHT_BRIGHTNESS
  bool can_reuse() const override { return true; }
#endif
};

}  // namespace esphome::light
