#pragma once

#include <new>

#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/core/helpers.h"
#include "light_color_values.h"
#include "light_state.h"
#include "light_transformer.h"

namespace esphome::light {

class LightTransitionTransformer : public LightTransformer {
 public:
#ifdef USE_LIGHT_MOVE
  /// light.move needs a linear transition; the default eases in and out.
  explicit LightTransitionTransformer(bool linear = false) : linear_(linear) {}
#endif

  void start() override {
    // When turning light on from off state, use target state and only increase brightness from zero.
    if (!this->start_values_.is_on() && this->target_values_.is_on()) {
      this->start_values_ = LightColorValues(this->target_values_);
      this->start_values_.set_brightness(0.0f);
    }
  }

  // The end and halfway values are built here from the stored start and target, which keeps the transformer small.
  optional<LightColorValues> apply() override {
    // An on/off light has no brightness to fade
    if (this->target_values_.get_color_mode() == ColorMode::ON_OFF)
      return this->target_values_;

    float p = this->get_progress_();
    const LightColorValues *start = &this->start_values_;
    const LightColorValues *end = &this->target_values_;
    // Left unbuilt unless a case below needs it, so the usual case does not fill a LightColorValues each step
    union Scratch {
      Scratch() {}
      LightColorValues values;
    } scratch;

    if (!this->target_values_.is_on() && this->start_values_.is_on()) {
      // When turning light off from on state, keep the start state and only decrease brightness to zero. The
      // target values stay as they are, as overwriting them breaks LightState logic.
      end = new (&scratch.values) LightColorValues(this->start_values_);
      scratch.values.set_brightness(0.0f);
    } else if (this->start_values_.get_color_mode() != this->target_values_.get_color_mode()) {
      // When changing color mode, go through off state, as color modes are orthogonal and there can't be two active.
      // The first half fades the start values off, the second half fades the target values on. Halfway is off.
      if (p <= 0.5f) {
        end = new (&scratch.values) LightColorValues(this->start_values_);
        scratch.values.set_state(false);
        p *= 2;
      } else {
        start = new (&scratch.values) LightColorValues(this->target_values_);
        scratch.values.set_state(false);
        p = (p - 0.5f) * 2;
      }
    }

#ifdef USE_LIGHT_MOVE
    float v = this->linear_ ? p : LightTransformer::smoothed_progress(p);
#else
    float v = LightTransformer::smoothed_progress(p);
#endif
    return LightColorValues::lerp(*start, *end, v);
  }

#ifdef USE_LIGHT_MOVE
 protected:
  bool linear_{false};
#endif
};

/// The transition LightOutput creates by default, kept by LightState for the next transition.
/// Subclasses of LightTransitionTransformer are not reused, so their own state starts fresh each time.
class DefaultLightTransitionTransformer final : public LightTransitionTransformer {
 public:
#ifdef USE_LIGHT_BRIGHTNESS
  bool can_reuse() const override { return true; }
#endif
};

#ifdef USE_LIGHT_BRIGHTNESS
class LightFlashTransformer : public LightTransformer {
 public:
  LightFlashTransformer(LightState &state) : state_(state) {}

  void start() override {
    this->transition_length_ = this->state_.get_flash_transition_length();
    if (this->transition_length_ * 2 > this->length_)
      this->transition_length_ = this->length_ / 2;

    this->begun_lightstate_restore_ = false;

    // first transition to original target
    this->transformer_ = this->state_.get_output()->create_default_transition();
    this->transformer_->setup(this->state_.current_values, this->target_values_, this->transition_length_);
  }

  optional<LightColorValues> apply() override {
    optional<LightColorValues> result = {};

    if (this->transformer_ == nullptr && millis() - this->start_time_ > this->length_ - this->transition_length_) {
      // second transition back to start value
      this->transformer_ = this->state_.get_output()->create_default_transition();
#ifdef USE_LIGHT_MOVE
      // From the flash target: a strip draws the flash itself and leaves current_values at the values before it
      this->transformer_->setup(this->get_target_values(), this->get_start_values(), this->transition_length_);
#else
      this->transformer_->setup(this->state_.current_values, this->get_start_values(), this->transition_length_);
#endif
      this->begun_lightstate_restore_ = true;
    }

    if (this->transformer_ != nullptr) {
      result = this->transformer_->apply();

      if (this->transformer_->is_finished()) {
        this->transformer_->stop();
        this->transformer_ = nullptr;
      }
    }

    return result;
  }

  // Restore the original values after the flash.
  void stop() override {
    if (this->transformer_ != nullptr) {
      this->transformer_->stop();
      this->transformer_ = nullptr;
    }
    this->state_.current_values = this->get_start_values();
    this->state_.remote_values = this->get_start_values();
#ifdef USE_LIGHT_TRANSITION_PUBLISH_INTERVAL
    // The light reports the end state itself once the transformer finishes
    if (this->state_.transition_publish_enabled_) {
#ifdef USE_LIGHT_PUBLISH_REASON
      this->state_.flash_end_pending_ = true;
#endif
      return;
    }
#endif
    this->state_.publish_state_(LightPublishReason::LIGHT_PUBLISH_REASON_FLASH_END);
  }

  bool is_finished() override { return this->begun_lightstate_restore_ && LightTransformer::is_finished(); }

#ifdef USE_LIGHT_MOVE
  // A strip draws the flash itself and leaves `current` at the values before it
  LightColorValues get_reached_values(const LightColorValues &current) override {
    if (this->transformer_ != nullptr)
      return this->transformer_->get_reached_values(current);
    return this->begun_lightstate_restore_ ? this->get_start_values() : this->get_target_values();
  }
  LightColorValues get_end_values(const LightColorValues & /*remote*/) const override {
    return this->get_start_values();
  }
#endif

 protected:
  LightState &state_;
  std::unique_ptr<LightTransformer> transformer_{nullptr};
  uint32_t transition_length_;
  bool begun_lightstate_restore_;
};
#else
/// A flash of an on/off light, which has nothing to fade: the target at once, then the start values.
class LightFlashTransformer : public LightTransformer {
 public:
  LightFlashTransformer(LightState &state) : state_(state) {}

  optional<LightColorValues> apply() override {
    if (!this->shows_target_) {
      this->shows_target_ = true;
      return this->target_values_;
    }
    if (millis() - this->start_time_ <= this->length_)
      return {};
    this->is_restored_ = true;
    return this->start_values_;
  }

  void stop() override {
    this->state_.current_values = this->start_values_;
    this->state_.remote_values = this->start_values_;
    this->state_.publish_state_(LightPublishReason::LIGHT_PUBLISH_REASON_FLASH_END);
  }

  // Not by time: it could run out between apply() and this call, before the start values were written
  bool is_finished() override { return this->is_restored_; }

 protected:
  LightState &state_;
  bool shows_target_{false};
  bool is_restored_{false};
};
#endif

}  // namespace esphome::light
