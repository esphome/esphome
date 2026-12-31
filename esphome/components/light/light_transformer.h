#pragma once

#include "esphome/core/defines.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "light_color_values.h"

namespace esphome::light {

/// Base class for all light color transformers, such as transitions or flashes.
class LightTransformer {
 public:
  virtual ~LightTransformer() = default;

  void setup(const LightColorValues &start_values, const LightColorValues &target_values, uint32_t length) {
    this->start_time_ = millis();
    this->length_ = length;
    this->start_values_ = start_values;
    this->target_values_ = target_values;
    this->start();
  }

  /// Indicates whether this transformation is finished.
  virtual bool is_finished() { return this->get_progress_() >= 1.0f; }

  /// This will be called before the transition is started.
  virtual void start() {}

  /// This will be called while the transformer is active to apply the transition to the light. Can either write to the
  /// light directly, or return LightColorValues that will be applied.
  virtual optional<LightColorValues> apply() = 0;

  /// This will be called after transition is finished.
  virtual void stop() {}

#ifdef USE_LIGHT_MOVE
  /// Where the transformation has got to; `current` is right unless apply() writes the output itself.
  virtual LightColorValues get_reached_values(const LightColorValues &current) { return current; }
  /// Where the light is left once this ends; `remote` is right unless it restores other values.
  virtual LightColorValues get_end_values(const LightColorValues &remote) const { return remote; }
#endif

#ifdef USE_LIGHT_BRIGHTNESS
  /// Whether this transformer can be set up again after it has started.
  /// Subclasses returning true must reset all state in setup() or start().
  virtual bool can_reuse() const { return false; }
#endif

  const LightColorValues &get_start_values() const { return this->start_values_; }

  const LightColorValues &get_target_values() const { return this->target_values_; }

#ifdef USE_LIGHT_TRANSITION_PUBLISH_INTERVAL
  uint32_t get_start_time() const { return this->start_time_; }
#endif

 protected:
  // This looks crazy, but it reduces to 6x^5 - 15x^4 + 10x^3 which is just a smooth sigmoid-like
  // transition from 0 to 1 on x = [0, 1]
  static float smoothed_progress(float x) { return x * x * x * (x * (x * 6.0f - 15.0f) + 10.0f); }

  /// The progress of this transition, on a scale of 0 to 1.
  float get_progress_() {
    uint32_t now = esphome::millis();
    uint32_t elapsed = now - this->start_time_;
    if (elapsed >= this->length_)
      return 1.0f;

    return clamp(elapsed / float(this->length_), 0.0f, 1.0f);
  }

  uint32_t start_time_;
  uint32_t length_;
  LightColorValues start_values_;
  LightColorValues target_values_;
};

}  // namespace esphome::light
