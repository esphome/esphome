#include "current_based_cover.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "esphome/core/application.h"
#include <algorithm>
#include <cfloat>
#include <cmath>

namespace esphome::current_based {

ESPHOME_LOG_TAG(TAG, "current_based.cover");

// No action blocks longer than this: it is the longest watchdog timeout that can be set
static constexpr uint32_t MAX_ACTION_MS = 60000;

using namespace esphome::cover;

/// Loop time since `start`. An action that blocks (sending by radio) can put the start after the time of this loop.
static uint32_t time_since(uint32_t start) {
  const uint32_t elapsed = App.get_loop_component_start_time() - start;
  return elapsed > UINT32_MAX - MAX_ACTION_MS ? 0 : elapsed;
}

CoverTraits CurrentBasedCover::get_traits() {
  auto traits = CoverTraits();
  traits.set_supports_stop(true);
  traits.set_supports_position(true);
  traits.set_supports_toggle(true);
  traits.set_is_assumed_state(false);
  return traits;
}
void CurrentBasedCover::control(const CoverCall &call) {
  auto opt_pos = call.get_position();
  if (opt_pos.has_value() && std::isnan(*opt_pos)) {
    ESP_LOGW(TAG, "'%s' - Position is not a number, command ignored", LOG_STR_ARG(this->get_log_name()));
    return;
  }
  // A command replaces a movement that waits for its start, and allows a rollback again
  this->command_count_++;
  const bool was_waiting = this->cancel_timeout(START_TIMEOUT_ID);
  this->rollback_done_ = false;
  if (call.get_stop()) {
    this->direction_idle_();
  }
  if (call.get_toggle().has_value()) {
    if (this->current_operation != COVER_OPERATION_IDLE) {
      this->start_direction_(COVER_OPERATION_IDLE);
      this->publish_();
    } else if (!was_waiting) {  // otherwise the toggle has stopped the movement that waited
      if (this->position == COVER_CLOSED || this->last_operation_ == COVER_OPERATION_CLOSING) {
        this->target_position_ = COVER_OPEN;
        this->start_direction_(COVER_OPERATION_OPENING);
      } else {
        this->target_position_ = COVER_CLOSED;
        this->start_direction_(COVER_OPERATION_CLOSING);
      }
    }
  }
  if (opt_pos.has_value()) {
    auto pos = *opt_pos;
    if (this->is_at_position_(pos)) {
      // already at target
    } else {
      auto op = pos < this->position ? COVER_OPERATION_CLOSING : COVER_OPERATION_OPENING;
      this->target_position_ = pos;
      this->start_direction_(op);
    }
  }
}
void CurrentBasedCover::setup() {
  auto restore = this->restore_state_();
  if (restore.has_value()) {
    CallbackGuard guard(*this);
    restore->apply(this);
  } else {
    this->position = 0.5f;
  }
  // The first movement after a restart does not wait, unless a command has already moved the cover (on_boot)
  if (this->start_dir_time_ == 0)
    this->start_dir_time_ = App.get_loop_component_start_time() - this->direction_change_wait_time_;
}

bool CurrentBasedCover::stop_by_current_() {
  // The current is not checked during start_sensing_delay: it may still be rising, or the sensor may still show
  // a reading from before the start.
  if (!this->is_initial_delay_finished_())
    return false;
  const bool opening = this->current_operation == COVER_OPERATION_OPENING;
  const LogString *direction = opening ? LOG_STR("opening") : LOG_STR("closing");
  sensor::Sensor *active_sensor = opening ? this->open_sensor_ : this->close_sensor_;
  if (this->malfunction_detection_ && (opening ? this->is_closing_() : this->is_opening_())) {  // Malfunction
    this->direction_idle_();
    this->notify_malfunction_();
    ESP_LOGI(TAG, "'%s' - Malfunction detected during %s. Current flow detected in %s circuit",
             LOG_STR_ARG(this->get_log_name()), LOG_STR_ARG(direction),
             LOG_STR_ARG(opening ? LOG_STR("close") : LOG_STR("open")));
  } else if (std::isnan(active_sensor->get_state())) {  // No reading: stop, but do not take it as an end position
    ESP_LOGW(TAG, "'%s' - No current reading during %s", LOG_STR_ARG(this->get_log_name()), LOG_STR_ARG(direction));
    this->direction_idle_();
  } else if (opening ? this->is_opening_blocked_() : this->is_closing_blocked_()) {  // Blocked
    ESP_LOGD(TAG, "'%s' - Obstacle detected during %s.", LOG_STR_ARG(this->get_log_name()), LOG_STR_ARG(direction));
    // Before the stop: a command from the stop action or a state callback cancels the rollback
    this->schedule_rollback_();
    this->direction_idle_();
  } else if (!(opening ? this->is_opening_() : this->is_closing_())) {  // End reached
    auto dur = time_since(this->start_dir_time_) / 1e3f;
    ESP_LOGD(TAG, "'%s' - %s position reached. Took %.1fs.", LOG_STR_ARG(this->get_log_name()),
             LOG_STR_ARG(opening ? LOG_STR("Open") : LOG_STR("Close")), dur);
    this->direction_idle_(opening ? COVER_OPEN : COVER_CLOSED);
  } else {
    return false;
  }
  return true;
}

bool CurrentBasedCover::stop_by_max_duration_() {
  if (time_since(this->start_dir_time_) <= this->max_duration_)
    return false;
  ESP_LOGD(TAG, "'%s' - Max duration reached. Stopping cover.", LOG_STR_ARG(this->get_log_name()));
  this->direction_idle_();
  return true;
}

void CurrentBasedCover::loop() {
  if (this->current_operation == COVER_OPERATION_IDLE)
    return;

  const uint32_t now = App.get_loop_component_start_time();

  if (!this->stop_by_current_())
    this->stop_by_max_duration_();

  // Recompute position every loop cycle
  this->recompute_position_();

  if (this->current_operation != COVER_OPERATION_IDLE && this->is_at_target_()) {
#ifdef USE_CURRENT_BASED_OPEN_END_MARGIN
    if (this->stops_early_()) {
      this->early_stop_();
    } else {
      this->direction_idle_();
    }
#else
    this->direction_idle_();
#endif
  }

  // Send current position every second
  if (this->current_operation != COVER_OPERATION_IDLE && now - this->last_publish_time_ > 1000) {
    this->publish_(false);
    this->last_publish_time_ = now;
  }
}

void CurrentBasedCover::publish_(bool save) {
  CallbackGuard guard(*this);
  this->publish_state(save);
}

void CurrentBasedCover::direction_idle_(float new_position) {
#ifdef USE_CURRENT_BASED_OPEN_END_MARGIN
  // Before the stop action: a movement that a command from it starts clears it again
  if (new_position == COVER_OPEN)
    this->opened_ = true;
#endif
  this->start_direction_(COVER_OPERATION_IDLE);
  if (new_position != FLT_MAX) {
    this->position = new_position;
#ifdef USE_CURRENT_BASED_OPEN_END_MARGIN
    if (new_position == COVER_OPEN) {
      this->past_open_ = this->open_end_ - COVER_OPEN;
      this->early_stops_ = 0;
    } else {
      this->past_open_ = 0.0f;
    }
#endif
  }
  this->publish_();
}

void CurrentBasedCover::schedule_rollback_() {
  // Only once: if the way back is blocked too, rolling back again would reverse the motor endlessly
  if (this->obstacle_rollback_ == 0 || this->rollback_done_)
    return;
  this->set_timeout(START_TIMEOUT_ID, this->direction_change_wait_time_, [this]() {
    ESP_LOGD(TAG, "'%s' - Rollback.", LOG_STR_ARG(this->get_log_name()));
    const bool was_opening = this->last_operation_ == COVER_OPERATION_OPENING;
    const float rollback = was_opening ? -this->obstacle_rollback_ : this->obstacle_rollback_;
    this->target_position_ = clamp(this->position + rollback, 0.0F, 1.0F);
    this->rollback_done_ = true;
    this->start_direction_(was_opening ? COVER_OPERATION_CLOSING : COVER_OPERATION_OPENING);
  });
}

void CurrentBasedCover::dump_config() {
  LOG_COVER("", "Endstop Cover", this);
  LOG_SUB_SENSORS(this);
  ESP_LOGCONFIG(TAG, "  Open moving current threshold: %.11fA", this->open_moving_current_threshold_);
  if (this->open_obstacle_current_threshold_ != FLT_MAX) {
    ESP_LOGCONFIG(TAG, "  Open obstacle current threshold: %.11fA", this->open_obstacle_current_threshold_);
  }
  ESP_LOGCONFIG(TAG,
                "  Open Duration: %.1fs\n"
                "  Close moving current threshold: %.11fA",
                this->open_duration_ / 1e3f, this->close_moving_current_threshold_);
  if (this->close_obstacle_current_threshold_ != FLT_MAX) {
    ESP_LOGCONFIG(TAG, "  Close obstacle current threshold: %.11fA", this->close_obstacle_current_threshold_);
  }
  ESP_LOGCONFIG(TAG,
                "  Close Duration: %.1fs\n"
                "  Obstacle Rollback: %.1f%%",
                this->close_duration_ / 1e3f, this->obstacle_rollback_ * 100);
  if (this->max_duration_ != UINT32_MAX) {
    ESP_LOGCONFIG(TAG, "  Maximum duration: %.1fs", this->max_duration_ / 1e3f);
  }
#ifdef USE_CURRENT_BASED_OPEN_END_MARGIN
  if (this->open_end_ != COVER_OPEN) {
    ESP_LOGCONFIG(TAG,
                  "  Open end margin: %.0fms\n"
                  "  Reference run every: %u openings",
                  this->time_to_end_(COVER_OPEN), this->max_early_stops_ + 1u);
  }
#endif
  ESP_LOGCONFIG(TAG,
                "  Start sensing delay: %.1fs\n"
                "  Direction change wait time: %.1fs\n"
                "  Malfunction detection: %s",
                this->start_sensing_delay_ / 1e3f, this->direction_change_wait_time_ / 1e3f,
                YESNO(this->malfunction_detection_));
}

void CurrentBasedCover::stop_prev_action_() {
  this->prev_command_action_.stop_action();
  this->prev_command_action_ = {};
}

bool CurrentBasedCover::is_opening_() const {
  return this->open_sensor_->get_state() > this->open_moving_current_threshold_;
}

bool CurrentBasedCover::is_opening_blocked_() const {
  if (this->open_obstacle_current_threshold_ == FLT_MAX) {
    return false;
  }
  return this->open_sensor_->get_state() > this->open_obstacle_current_threshold_;
}

bool CurrentBasedCover::is_closing_() const {
  return this->close_sensor_->get_state() > this->close_moving_current_threshold_;
}

bool CurrentBasedCover::is_closing_blocked_() const {
  if (this->close_obstacle_current_threshold_ == FLT_MAX) {
    return false;
  }
  return this->close_sensor_->get_state() > this->close_obstacle_current_threshold_;
}
bool CurrentBasedCover::is_initial_delay_finished_() const {
  return time_since(this->start_dir_time_) > this->start_sensing_delay_;
}

bool CurrentBasedCover::is_at_position_(float pos) const {
  float position = this->position;
#ifdef USE_CURRENT_BASED_OPEN_END_MARGIN
  if (this->open_end_ != COVER_OPEN) {
    if (pos != COVER_OPEN) {
      position += this->past_open_;
    } else if (!this->opened_ && !this->in_callback_) {
      // The cover is shown as open from the early stop on, also if the opening was stopped or closing has started
      return false;
    }
  }
#endif
  return fabsf(position - pos) < 0.01f;
}

bool CurrentBasedCover::is_at_target_() const {
  switch (this->current_operation) {
    case COVER_OPERATION_OPENING:
      if (this->target_position_ == COVER_OPEN && !this->stops_early_()) {
        if (!this->is_initial_delay_finished_())  // During initial delay, state is assumed
          return false;
        return !this->is_opening_();
      }
      return this->position >= this->target_position_;
    case COVER_OPERATION_CLOSING:
      if (this->target_position_ == COVER_CLOSED) {
        if (!this->is_initial_delay_finished_())  // During initial delay, state is assumed
          return false;
        return !this->is_closing_();
      }
      return this->position <= this->target_position_;
    case COVER_OPERATION_IDLE:
    default:
      return true;
  }
}
#ifdef USE_CURRENT_BASED_OPEN_END_MARGIN
void CurrentBasedCover::schedule_early_stop_() {
  if (!this->stops_early_())
    return;
  // The loop may run too seldom (loop_interval) to stop within the margin
  const uint32_t left = std::max(this->time_to_end_(this->position) - this->time_to_end_(COVER_OPEN), 0.0f);
  const uint32_t passed = millis() - this->last_recompute_time_;
  this->set_timeout(EARLY_STOP_TIMEOUT_ID, left - std::min(left, passed), [this]() {
    if (!this->stops_early_())
      return;  // stopped, reversed, or no longer stopping early
    // The loop may not have run for a while: another reason to stop goes first
    if (!this->stop_by_current_() && !this->stop_by_max_duration_())
      this->early_stop_();
  });
}

void CurrentBasedCover::early_stop_() {
  this->recompute_position_();
  this->position = COVER_OPEN;  // the timeout may come a little before the position is rounded up to it
  this->early_stops_++;
  this->opened_ = true;
  ESP_LOGD(TAG, "'%s' - Stopping before the open end.", LOG_STR_ARG(this->get_log_name()));
  this->direction_idle_();
}
#endif

void CurrentBasedCover::start_direction_(CoverOperation dir) {
  // A stop at standstill still runs the stop action, as a relay may be on. Not while that action runs: with a
  // cover.stop in it, it would call itself endlessly.
  const bool standstill = this->current_operation == COVER_OPERATION_IDLE && dir == COVER_OPERATION_IDLE;
  if (dir == this->current_operation && (!standstill || this->stop_running_)) {
#ifdef USE_CURRENT_BASED_OPEN_END_MARGIN
    this->schedule_early_stop_();  // the target may be new
#endif
    return;
  }

  if (dir != COVER_OPERATION_IDLE && this->current_operation != COVER_OPERATION_IDLE) {
    // Change of direction: stop first, so both directions are never driven at once
    const uint8_t command = this->command_count_;
    this->start_direction_(COVER_OPERATION_IDLE);
    if (command != this->command_count_) {
      // A command from the stop action, also a stop, replaces this movement
      ESP_LOGD(TAG, "'%s' - Change of direction replaced by a command from the stop action",
               LOG_STR_ARG(this->get_log_name()));
      this->publish_();
      return;
    }
  }

  if (dir != COVER_OPERATION_IDLE && dir != this->last_operation_) {
    // The motor must not be reversed at once. An interlock_wait_time of the relays does not help here: it only acts
    // if the other relay is still on, and the stop action has switched it off.
    const uint32_t stopped_for = time_since(this->start_dir_time_);
    if (stopped_for < this->direction_change_wait_time_) {
      this->set_timeout(START_TIMEOUT_ID, this->direction_change_wait_time_ - stopped_for,
                        [this, dir]() { this->start_direction_(dir); });
      this->publish_();  // a command may replace the waiting start, so show the standstill now
      return;
    }
  }

  this->recompute_position_();
  TriggerTarget<> action;
  switch (dir) {
    case COVER_OPERATION_IDLE:
      action = this->stop_action_;
      break;
    case COVER_OPERATION_OPENING:
      this->last_operation_ = dir;
      action = this->open_action_;
#ifdef USE_CURRENT_BASED_OPEN_END_MARGIN
      // Already past the early stop (rollback or toggle): only the open end is left as a target
      if (this->position >= COVER_OPEN)
        this->early_stops_ = this->max_early_stops_;
#endif
      break;
    case COVER_OPERATION_CLOSING:
      this->last_operation_ = dir;
      action = this->close_action_;
      break;
    default:
      return;
  }

  this->current_operation = dir;
#ifdef USE_CURRENT_BASED_OPEN_END_MARGIN
  if (dir != COVER_OPERATION_IDLE)
    this->opened_ = false;
#endif

  if (!standstill)
    this->stop_prev_action_();
  // Before the trigger: a command from the action starts a newer movement, which must own the action and timing
  this->prev_command_action_ = action;
  this->start_dir_time_ = this->last_recompute_time_ = millis();
  const bool stop_running = this->stop_running_;
  this->stop_running_ = dir == COVER_OPERATION_IDLE;
  {
    CallbackGuard guard(*this);
    if (standstill) {
      action.trigger_if_idle();
    } else {
      action.trigger();
    }
  }
  this->stop_running_ = stop_running;
  // The movement starts when the action is done, unless a command from the action has started another one
  if (this->current_operation == dir) {
    this->start_dir_time_ = this->last_recompute_time_ = millis();
    if (dir != COVER_OPERATION_IDLE) {
      // Not only with the next periodic update: a short movement could end before it
      this->last_publish_time_ = App.get_loop_component_start_time();
#ifdef USE_CURRENT_BASED_OPEN_END_MARGIN
      this->schedule_early_stop_();
#endif
      this->publish_(false);
    }
  }
}
#ifdef USE_CURRENT_BASED_OPEN_END_MARGIN
float CurrentBasedCover::time_to_end_(float way) const {
  const float part = std::max(COVER_OPEN - way / this->open_end_, 0.0f);
  if (!this->opens_slower_below_())
    return part * this->open_duration_;
  return part * (this->close_duration_ + part * (this->open_duration_ - this->close_duration_));
}

float CurrentBasedCover::part_below_end_(float time) const {
  if (!this->opens_slower_below_())
    return time / this->open_duration_;
  // Solves the quadratic equation of time_to_end_() in the form that also holds for almost equal durations
  const float close = this->close_duration_;
  return 2.0f * time / (close + sqrtf(close * close + 4.0f * (this->open_duration_ - this->close_duration_) * time));
}
#endif

void CurrentBasedCover::recompute_position_() {
  if (this->current_operation == COVER_OPERATION_IDLE)
    return;

  float dir;
  float action_dur;
  switch (this->current_operation) {
    case COVER_OPERATION_OPENING:
      dir = 1.0F;
      action_dur = this->open_duration_;
      break;
    case COVER_OPERATION_CLOSING:
      dir = -1.0F;
      action_dur = this->close_duration_;
      break;
    default:
      return;
  }

  const uint32_t elapsed = time_since(this->last_recompute_time_);
#ifdef USE_CURRENT_BASED_OPEN_END_MARGIN
  if (elapsed == 0)
    return;  // the way to the time and back could round the early stop to just below COVER_OPEN
  // The position covers the way from the closed end to the early stop, past_open_ the rest up to the open end
  float from_closed;  // in units of the position
  if (this->open_end_ != COVER_OPEN && this->current_operation == COVER_OPERATION_OPENING) {
    const float left = std::max(this->time_to_end_(this->position + this->past_open_) - elapsed, 0.0f);
    from_closed = (COVER_OPEN - this->part_below_end_(left)) * this->open_end_;
  } else {
    from_closed = this->position + this->past_open_ + dir * elapsed / action_dur * this->open_end_;
  }
  from_closed = clamp(from_closed, COVER_CLOSED, this->open_end_);
  this->position = std::min(from_closed, COVER_OPEN);
  this->past_open_ = from_closed - this->position;
#else
  this->position = clamp(this->position + dir * elapsed / action_dur, COVER_CLOSED, COVER_OPEN);
#endif

  this->last_recompute_time_ += elapsed;
}

}  // namespace esphome::current_based
