#include "esphome/core/defines.h"
#if defined(USE_BINARY_SENSOR_CLICK_TRIGGER) || defined(USE_BINARY_SENSOR_MULTI_CLICK_TRIGGER) || \
    defined(USE_BINARY_SENSOR_LONG_PRESS_TRIGGER)

#include "automation.h"
#include "esphome/core/log.h"

namespace esphome::binary_sensor {

#ifdef USE_BINARY_SENSOR_MULTI_CLICK_TRIGGER

ESPHOME_LOG_TAG(TAG, "binary_sensor.automation");

// MultiClickBase timeout IDs.
// MultiClickBase is its own Component instance, so the scheduler scopes
// IDs by component pointer — no risk of collisions between instances.
constexpr uint32_t MULTICLICK_TRIGGER_ID = 0;
constexpr uint32_t MULTICLICK_COOLDOWN_ID = 1;
constexpr uint32_t MULTICLICK_IS_VALID_ID = 2;
constexpr uint32_t MULTICLICK_IS_NOT_VALID_ID = 3;

void MultiClickBase::on_state_(bool state) {
  // Handle duplicate events
  if (state == this->last_state_) {
    return;
  }
  this->last_state_ = state;

  // Cooldown: Do not immediately try matching after having invalid timing
  if (this->is_in_cooldown_) {
    return;
  }

  if (this->at_index_ == 0) {
    // Start matching
    MultiClickTriggerEvent evt = this->timing_[0];
    if (evt.state == state) {
      ESP_LOGV(TAG, "START min=%" PRIu32 " max=%" PRIu32, evt.min_length, evt.max_length);
      ESP_LOGV(TAG, "Multi Click: Starting multi click action!");
      this->at_index_ = 1;
      if (this->timing_count_ == 1 && evt.max_length == 4294967294UL) {
        this->set_timeout(MULTICLICK_TRIGGER_ID, evt.min_length, [this]() { this->trigger_(); });
      } else {
        this->schedule_is_valid_(evt.min_length);
        this->schedule_is_not_valid_(evt.max_length);
      }
    } else {
      ESP_LOGV(TAG, "Multi Click: action not started because first level does not match!");
    }

    return;
  }

  if (!this->is_valid_) {
    this->schedule_cooldown_();
    return;
  }

  uint8_t at_index = this->at_index_;
  if (at_index == this->timing_count_) {
    this->trigger_();
    return;
  }

  MultiClickTriggerEvent evt = this->timing_[at_index];

  if (evt.max_length != 4294967294UL) {
    ESP_LOGV(TAG, "A i=%u min=%" PRIu32 " max=%" PRIu32, at_index, evt.min_length, evt.max_length);
    this->schedule_is_valid_(evt.min_length);
    this->schedule_is_not_valid_(evt.max_length);
  } else if (at_index + 1 != this->timing_count_) {
    ESP_LOGV(TAG, "B i=%u min=%" PRIu32, at_index, evt.min_length);
    this->cancel_timeout(MULTICLICK_IS_NOT_VALID_ID);
    this->schedule_is_valid_(evt.min_length);
  } else {
    ESP_LOGV(TAG, "C i=%u min=%" PRIu32, at_index, evt.min_length);
    this->is_valid_ = false;
    this->cancel_timeout(MULTICLICK_IS_NOT_VALID_ID);
    this->set_timeout(MULTICLICK_TRIGGER_ID, evt.min_length, [this]() { this->trigger_(); });
  }

  this->at_index_ = at_index + 1;
}
void MultiClickBase::schedule_cooldown_() {
  ESP_LOGV(TAG, "Multi Click: Invalid length of press, starting cooldown of %" PRIu32 " ms", this->invalid_cooldown_);
  this->is_in_cooldown_ = true;
  this->set_timeout(MULTICLICK_COOLDOWN_ID, this->invalid_cooldown_, [this]() {
    ESP_LOGV(TAG, "Multi Click: Cooldown ended, matching is now enabled again.");
    this->is_in_cooldown_ = false;
  });
  this->at_index_ = 0;
  this->cancel_timeout(MULTICLICK_TRIGGER_ID);
  this->cancel_timeout(MULTICLICK_IS_VALID_ID);
  this->cancel_timeout(MULTICLICK_IS_NOT_VALID_ID);
}
void MultiClickBase::schedule_is_valid_(uint32_t min_length) {
  if (min_length == 0) {
    this->is_valid_ = true;
    return;
  }
  this->is_valid_ = false;
  this->set_timeout(MULTICLICK_IS_VALID_ID, min_length, [this]() {
    ESP_LOGV(TAG, "Multi Click: You can now %s the button.",
             this->parent_->state ? LOG_STR_LITERAL("RELEASE") : LOG_STR_LITERAL("PRESS"));
    this->is_valid_ = true;
  });
}
void MultiClickBase::schedule_is_not_valid_(uint32_t max_length) {
  this->set_timeout(MULTICLICK_IS_NOT_VALID_ID, max_length, [this]() {
    ESP_LOGV(TAG, "Multi Click: You waited too long to %s.",
             this->parent_->state ? LOG_STR_LITERAL("RELEASE") : LOG_STR_LITERAL("PRESS"));
    this->is_valid_ = false;
    this->schedule_cooldown_();
  });
}
void MultiClickBase::cancel() {
  ESP_LOGV(TAG, "Multi Click: Sequence explicitly cancelled.");
  this->is_valid_ = false;
  this->schedule_cooldown_();
}
void MultiClickBase::trigger_() {
  ESP_LOGV(TAG, "Multi Click: Hooray, multi click is valid. Triggering!");
  this->at_index_ = 0;
  this->cancel_timeout(MULTICLICK_TRIGGER_ID);
  this->cancel_timeout(MULTICLICK_IS_VALID_ID);
  this->cancel_timeout(MULTICLICK_IS_NOT_VALID_ID);
  this->fire();
}

#endif  // USE_BINARY_SENSOR_MULTI_CLICK_TRIGGER

#ifdef USE_BINARY_SENSOR_CLICK_TRIGGER
bool match_interval(uint32_t min_length, uint32_t max_length, uint32_t length) {
  if (max_length == 0) {
    return length >= min_length;
  } else {
    return length >= min_length && length <= max_length;
  }
}

bool ClickDetector::check(bool state, uint32_t min_length, uint32_t max_length) {
  if (state) {
    this->start_time_ = millis();
    return false;
  }
  return match_interval(min_length, max_length, millis() - this->start_time_);
}

bool DoubleClickDetector::check(bool state, uint32_t min_length, uint32_t max_length) {
  const uint32_t now = millis();
  if (state && this->start_time_ != 0 && this->end_time_ != 0 &&
      match_interval(min_length, max_length, this->end_time_ - this->start_time_) &&
      match_interval(min_length, max_length, now - this->end_time_)) {
    this->start_time_ = 0;
    this->end_time_ = 0;
    return true;
  }
  this->start_time_ = this->end_time_;
  this->end_time_ = now;
  return false;
}
#endif  // USE_BINARY_SENSOR_CLICK_TRIGGER

#ifdef USE_BINARY_SENSOR_LONG_PRESS_TRIGGER
// Each stage is its own Component, so the scheduler scopes this ID per stage.
constexpr uint32_t LONG_PRESS_ID = 0;

void PressBase::on_state_(bool state) {
  if (state == this->pressed_) {
    return;
  }
  this->pressed_ = state;
  if (state) {
    this->tracking_ = true;
    this->state_->long_fired = false;
    this->on_press_();
  } else if (this->tracking_) {
    this->tracking_ = false;
    this->on_release_();
  }
}

void PressBase::on_invalidate_() {
  this->pressed_ = false;
  if (this->tracking_) {
    this->tracking_ = false;
    this->on_cancel_();
  }
}

void LongPressStage::on_press_() {
  this->set_timeout(LONG_PRESS_ID, this->min_length_, [this]() {
    this->state_->long_fired = true;
    this->fire();
  });
}

void LongPressStage::on_release_() { this->cancel_timeout(LONG_PRESS_ID); }

void LongPressStage::on_cancel_() { this->cancel_timeout(LONG_PRESS_ID); }

void ShortClick::on_release_() {
  // Timers run from the scheduler, never inside this callback, so a stage cannot fire
  // between the release and this check: short and long never both fire for one press.
  if (!this->state_->long_fired && millis() - this->start_time_ >= this->min_length_) {
    this->fire();
  }
}
#endif  // USE_BINARY_SENSOR_LONG_PRESS_TRIGGER

}  // namespace esphome::binary_sensor

#endif  // USE_BINARY_SENSOR_CLICK_TRIGGER || USE_BINARY_SENSOR_MULTI_CLICK_TRIGGER ||
        // USE_BINARY_SENSOR_LONG_PRESS_TRIGGER
