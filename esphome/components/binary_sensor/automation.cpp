#include "esphome/core/defines.h"
#if defined(USE_BINARY_SENSOR_CLICK_TRIGGER) || defined(USE_BINARY_SENSOR_MULTI_CLICK_TRIGGER)

#include "automation.h"
#include "esphome/core/log.h"

namespace esphome::binary_sensor {

#ifdef USE_BINARY_SENSOR_MULTI_CLICK_TRIGGER

ESPHOME_LOG_TAG(TAG, "binary_sensor.automation");

// Each automation has four timers: its index times TIMERS_PER_AUTOMATION plus one of these.
constexpr uint32_t MULTICLICK_TRIGGER_ID = 0;
constexpr uint32_t MULTICLICK_COOLDOWN_ID = 1;
constexpr uint32_t MULTICLICK_IS_VALID_ID = 2;
constexpr uint32_t MULTICLICK_IS_NOT_VALID_ID = 3;
constexpr uint32_t TIMERS_PER_AUTOMATION = 4;
// A timing event with no maximum length
constexpr uint32_t NO_MAX_LENGTH = 4294967294UL;

static uint32_t timer_id(uint8_t index, uint32_t timer) { return index * TIMERS_PER_AUTOMATION + timer; }

void MultiClickTracker::on_state_(bool state) {
  // Handle duplicate events
  if (state == this->last_state_) {
    return;
  }
  this->last_state_ = state;
  for (uint8_t i = 0; i < this->count_; i++) {
    this->step_(i, state);
  }
}

void MultiClickTracker::step_(uint8_t index, bool state) {
  MultiClickState &st = this->states_[index];
  // Cooldown: Do not immediately try matching after having invalid timing
  if (st.in_cooldown) {
    return;
  }

  const auto &automation = progmem_load(&this->automations_[index]);
  if (st.at_index == 0) {
    // Start matching
    const auto &evt = progmem_load(&automation.timing[0]);
    if (evt.state == state) {
      ESP_LOGV(TAG, "START min=%" PRIu32 " max=%" PRIu32, evt.min_length, evt.max_length);
      ESP_LOGV(TAG, "Multi Click: Starting multi click action!");
      st.at_index = 1;
      if (automation.timing_count == 1 && evt.max_length == NO_MAX_LENGTH) {
        this->schedule_trigger_(index, evt.min_length);
      } else {
        this->schedule_is_valid_(index, evt.min_length);
        this->schedule_is_not_valid_(index, evt.max_length);
      }
    } else {
      ESP_LOGV(TAG, "Multi Click: action not started because first level does not match!");
    }

    return;
  }

  if (!st.valid) {
    this->schedule_cooldown_(index);
    return;
  }

  uint8_t at_index = st.at_index;
  if (at_index == automation.timing_count) {
    this->trigger_(index);
    return;
  }

  const auto &evt = progmem_load(&automation.timing[at_index]);

  if (evt.max_length != NO_MAX_LENGTH) {
    ESP_LOGV(TAG, "A i=%u min=%" PRIu32 " max=%" PRIu32, at_index, evt.min_length, evt.max_length);
    this->schedule_is_valid_(index, evt.min_length);
    this->schedule_is_not_valid_(index, evt.max_length);
  } else if (at_index + 1u != automation.timing_count) {
    ESP_LOGV(TAG, "B i=%u min=%" PRIu32, at_index, evt.min_length);
    this->cancel_timeout(timer_id(index, MULTICLICK_IS_NOT_VALID_ID));
    this->schedule_is_valid_(index, evt.min_length);
  } else {
    ESP_LOGV(TAG, "C i=%u min=%" PRIu32, at_index, evt.min_length);
    st.valid = false;
    this->cancel_timeout(timer_id(index, MULTICLICK_IS_NOT_VALID_ID));
    this->schedule_trigger_(index, evt.min_length);
  }

  st.at_index = at_index + 1;
}
void MultiClickTracker::schedule_cooldown_(uint8_t index) {
  const uint32_t cooldown = progmem_load(&this->automations_[index]).invalid_cooldown;
  ESP_LOGV(TAG, "Multi Click: Invalid length of press, starting cooldown of %" PRIu32 " ms", cooldown);
  this->states_[index].in_cooldown = true;
  this->set_timeout(timer_id(index, MULTICLICK_COOLDOWN_ID), cooldown, [this, index]() {
    ESP_LOGV(TAG, "Multi Click: Cooldown ended, matching is now enabled again.");
    this->states_[index].in_cooldown = false;
  });
  this->states_[index].at_index = 0;
  this->cancel_timers_(index);
}
void MultiClickTracker::schedule_is_valid_(uint8_t index, uint32_t min_length) {
  if (min_length == 0) {
    this->states_[index].valid = true;
    return;
  }
  this->states_[index].valid = false;
  this->set_timeout(timer_id(index, MULTICLICK_IS_VALID_ID), min_length, [this, index]() {
    ESP_LOGV(TAG, "Multi Click: You can now %s the button.",
             this->parent_->state ? LOG_STR_LITERAL("RELEASE") : LOG_STR_LITERAL("PRESS"));
    this->states_[index].valid = true;
  });
}
void MultiClickTracker::schedule_is_not_valid_(uint8_t index, uint32_t max_length) {
  this->set_timeout(timer_id(index, MULTICLICK_IS_NOT_VALID_ID), max_length, [this, index]() {
    ESP_LOGV(TAG, "Multi Click: You waited too long to %s.",
             this->parent_->state ? LOG_STR_LITERAL("RELEASE") : LOG_STR_LITERAL("PRESS"));
    this->states_[index].valid = false;
    this->schedule_cooldown_(index);
  });
}
void MultiClickTracker::schedule_trigger_(uint8_t index, uint32_t delay) {
  this->set_timeout(timer_id(index, MULTICLICK_TRIGGER_ID), delay, [this, index]() { this->trigger_(index); });
}
void MultiClickTracker::cancel_timers_(uint8_t index) {
  this->cancel_timeout(timer_id(index, MULTICLICK_TRIGGER_ID));
  this->cancel_timeout(timer_id(index, MULTICLICK_IS_VALID_ID));
  this->cancel_timeout(timer_id(index, MULTICLICK_IS_NOT_VALID_ID));
}
void MultiClickTracker::trigger_(uint8_t index) {
  ESP_LOGV(TAG, "Multi Click: Hooray, multi click is valid. Triggering!");
  this->states_[index].at_index = 0;
  this->cancel_timers_(index);
  progmem_load(&this->automations_[index]).fire();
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

}  // namespace esphome::binary_sensor

#endif  // USE_BINARY_SENSOR_CLICK_TRIGGER || USE_BINARY_SENSOR_MULTI_CLICK_TRIGGER
