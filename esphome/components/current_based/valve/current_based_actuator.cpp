#include "current_based_actuator.h"

#include <algorithm>
#include <cmath>

namespace esphome::current_based {

static constexpr float POSITION_OPEN = 1.0f;
static constexpr float POSITION_CLOSED = 0.0f;
/// Commands closer than this to the current position do not start a run. Small enough for steps of 1 %.
static constexpr float POSITION_TOLERANCE = 0.005f;
/// The shortest run worth starting: relays and the loop are not more exact than this.
static constexpr float MIN_RUN_MS = 50.0f;
/// Limits of the run-time estimate. The run time alone does not confirm an end position: otherwise the valve would
/// report "open" or "closed" (and fire on_open/on_closed) while the motor still runs towards the end switch.
static constexpr float ESTIMATE_MIN = 0.01f;
static constexpr float ESTIMATE_MAX = 0.99f;
/// Interval for publishing the position while moving.
static constexpr uint32_t PROGRESS_INTERVAL_MS = 1000;
/// No action blocks longer than this: it is the longest watchdog timeout that can be set.
static constexpr uint32_t MAX_ACTION_MS = 60000;

static float clamp_position(float position) { return std::clamp(position, POSITION_CLOSED, POSITION_OPEN); }

/// Time from `start` to `now`; 0 if `start` is later, which an action that blocked can cause (see action_done()).
static uint32_t time_since(uint32_t now, uint32_t start) {
  const uint32_t elapsed = now - start;
  return elapsed > UINT32_MAX - MAX_ACTION_MS ? 0 : elapsed;
}

static bool is_end_position(float position) { return position == POSITION_OPEN || position == POSITION_CLOSED; }

/// The estimate never gets past its limits, so a target between them and an end would run into the end switch.
static float limit_target(float target) {
  return is_end_position(target) ? target : std::clamp(target, ESTIMATE_MIN, ESTIMATE_MAX);
}

void CurrentBasedActuator::set_position(float position) {
  // A restored state may hold NaN; std::clamp would pass it on.
  this->position_ = std::isnan(position) ? 0.5f : clamp_position(position);
  this->end_confirmed_ = false;
}

Step CurrentBasedActuator::stop(uint32_t now) {
  this->rolled_back_ = false;
  this->waiting_ = Motion::MOTION_STOP;
  Step step{this->motion_};
  this->start_(now, Motion::MOTION_STOP);
  step.publish = Publish::PUBLISH_STATE;
  return step;
}

Step CurrentBasedActuator::toggle(uint32_t now) {
  if (this->motion_ != Motion::MOTION_STOP)
    return this->stop(now);
  this->rolled_back_ = false;
  if (this->is_waiting()) {
    // The valve is already on its way, so the toggle stops it.
    this->waiting_ = Motion::MOTION_STOP;
    return Step{this->motion_};
  }
  if (this->position_ == POSITION_CLOSED || this->last_motion_ == Motion::MOTION_CLOSE) {
    this->target_ = POSITION_OPEN;
    return this->run_(now, Motion::MOTION_OPEN);
  }
  this->target_ = POSITION_CLOSED;
  return this->run_(now, Motion::MOTION_CLOSE);
}

Step CurrentBasedActuator::move_to(uint32_t now, float target) {
  this->rolled_back_ = false;
  this->waiting_ = Motion::MOTION_STOP;
  target = clamp_position(target);
  this->recompute_position_(now);
  const bool end = is_end_position(target);
  bool there = std::fabs(this->position_ - target) < this->tolerance_(target);
  if (!end) {
    target = limit_target(target);
    there = there || std::fabs(this->position_ - target) < this->tolerance_(target);
  }
  if (there) {
    if (!end) {
      // Already there. While moving, a command to the current position means: stay here.
      if (this->motion_ != Motion::MOTION_STOP)
        return this->stop(now);
      return Step{this->motion_};
    }
    // An end position counts as reached only when the current confirmed it. Otherwise drive into the end switch:
    // that is what corrects a drifted or restored position.
    if (this->end_confirmed_)
      return Step{this->motion_};
  }
  this->target_ = target;
  Motion motion;
  if (end) {
    motion = target == POSITION_OPEN ? Motion::MOTION_OPEN : Motion::MOTION_CLOSE;
  } else {
    motion = target < this->position_ ? Motion::MOTION_CLOSE : Motion::MOTION_OPEN;
  }
  return this->run_(now, motion);
}

Step CurrentBasedActuator::loop(uint32_t now, Reading open, Reading close) {
  Step step{this->motion_};
  if (this->motion_ == Motion::MOTION_STOP)
    return step;

  const bool opening = this->motion_ == Motion::MOTION_OPEN;
  const Reading &reading = opening ? open : close;
  const Reading &other = opening ? close : open;
  const float moving = opening ? this->open_moving_ : this->close_moving_;
  const float obstacle = opening ? this->open_obstacle_ : this->close_obstacle_;
  const float other_moving = opening ? this->close_moving_ : this->open_moving_;
  const uint32_t run_ms = time_since(now, this->start_time_);

  // The current is only judged after start_sensing_delay, and only by readings taken after it: an older reading may
  // be from before the run (or idle), and the inrush current may exceed the obstacle threshold.
  if (run_ms > this->start_sensing_delay_) {
    if (this->malfunction_detection_ && this->counts_(other, now) && other.value > other_moving) {
      step.event = Event::EVENT_MALFUNCTION;
    } else if (!this->counts_(reading, now)) {
      // No reading since the delay ended: a slow sensor may still deliver one, a stuck one does not.
      if (run_ms - this->start_sensing_delay_ > this->sensor_timeout_)
        step.event = Event::EVENT_NO_READING;
    } else if (std::isnan(reading.value) || now - reading.time > this->sensor_timeout_) {
      step.event = Event::EVENT_NO_READING;
    } else if (reading.value > obstacle) {
      step.event = Event::EVENT_BLOCKED;
    } else if (!(reading.value > moving)) {
      step.event = opening ? Event::EVENT_OPEN_REACHED : Event::EVENT_CLOSED_REACHED;
    }
  }
  if (step.event == Event::EVENT_NONE && run_ms > this->max_duration_) {
    this->recompute_position_(now);
    // Towards an end position the run time is used up but the current never fell (moving threshold too low, or no
    // end switch). The run time says the end is reached; take it as confirmed, so a repeated command to this end
    // does not run the motor for max_duration again and again.
    const bool towards_end = opening ? this->target_ == POSITION_OPEN : this->target_ == POSITION_CLOSED;
    const bool estimate_at_end = opening ? this->position_ >= ESTIMATE_MAX : this->position_ <= ESTIMATE_MIN;
    if (!this->counts_(reading, now)) {
      // Not one reading in the whole run: nothing says that the motor ran at all.
      step.event = Event::EVENT_NO_READING;
    } else {
      step.event = towards_end && estimate_at_end ? Event::EVENT_END_NOT_DETECTED : Event::EVENT_MAX_DURATION;
    }
  }

  if (step.event == Event::EVENT_NONE) {
    this->recompute_position_(now);
    if (this->is_at_target_())
      step.event = Event::EVENT_TARGET_REACHED;
  }

  if (step.event != Event::EVENT_NONE) {
    step.run_ms = run_ms;
    this->start_(now, Motion::MOTION_STOP);
    if (step.event == Event::EVENT_OPEN_REACHED) {
      this->position_ = POSITION_OPEN;
      this->end_confirmed_ = true;
    } else if (step.event == Event::EVENT_CLOSED_REACHED) {
      this->position_ = POSITION_CLOSED;
      this->end_confirmed_ = true;
    } else if (step.event == Event::EVENT_END_NOT_DETECTED) {
      this->position_ = opening ? POSITION_OPEN : POSITION_CLOSED;
      this->end_confirmed_ = true;
    } else if (step.event == Event::EVENT_BLOCKED && this->obstacle_rollback_ != 0.0f && !this->rolled_back_) {
      // Only once: if the way back is blocked too, the valve stays where it is instead of reversing again and again.
      this->rolled_back_ = true;
      this->waiting_ = opening ? Motion::MOTION_CLOSE : Motion::MOTION_OPEN;
      this->target_ = limit_target(
          clamp_position(this->position_ + (opening ? -this->obstacle_rollback_ : this->obstacle_rollback_)));
    }
    step.publish = Publish::PUBLISH_STATE;
    return step;
  }

  if (time_since(now, this->last_publish_time_) > PROGRESS_INTERVAL_MS) {
    this->last_publish_time_ = now;
    step.publish = Publish::PUBLISH_PROGRESS;
  }
  return step;
}

uint32_t CurrentBasedActuator::wait_left(uint32_t now) const {
  const uint32_t stopped_for = time_since(now, this->start_time_);
  return this->has_run_ && stopped_for < this->direction_change_wait_time_
             ? this->direction_change_wait_time_ - stopped_for
             : 0;
}

Step CurrentBasedActuator::start_waiting(uint32_t now) {
  Step step{this->motion_};
  if (this->is_waiting())
    this->start_(now, this->waiting_);
  return step;
}

void CurrentBasedActuator::action_done(uint32_t now) {
  this->start_time_ = now;
  this->last_recompute_time_ = now;
  this->last_publish_time_ = now;
}

Step CurrentBasedActuator::run_(uint32_t now, Motion motion) {
  Step step{this->motion_};
  if (this->motion_ != Motion::MOTION_STOP && this->motion_ != motion) {
    this->start_(now, Motion::MOTION_STOP);
    this->waiting_ = motion;
    step.publish = Publish::PUBLISH_STATE;
  } else if (this->motion_ == Motion::MOTION_STOP && this->last_motion_ != motion && this->wait_left(now) > 0) {
    this->waiting_ = motion;
  } else {
    this->start_(now, motion);
  }
  return step;
}

void CurrentBasedActuator::start_(uint32_t now, Motion motion) {
  if (motion == this->motion_)
    return;
  this->recompute_position_(now);
  this->motion_ = motion;
  this->waiting_ = Motion::MOTION_STOP;
  if (motion != Motion::MOTION_STOP) {
    this->has_run_ = true;
    this->last_motion_ = motion;
    this->end_confirmed_ = false;
  }
  this->start_time_ = now;
  this->last_recompute_time_ = now;
  this->last_publish_time_ = now;
}

void CurrentBasedActuator::recompute_position_(uint32_t now) {
  float direction = 0.0f;
  uint32_t duration = 0;
  switch (this->motion_) {
    case Motion::MOTION_OPEN:
      direction = 1.0f;
      duration = this->open_duration_;
      break;
    case Motion::MOTION_CLOSE:
      direction = -1.0f;
      duration = this->close_duration_;
      break;
    case Motion::MOTION_STOP:
      return;
  }
  const uint32_t elapsed = time_since(now, this->last_recompute_time_);
  this->last_recompute_time_ += elapsed;
  const float position = this->position_ + direction * static_cast<float>(elapsed) / static_cast<float>(duration);
  // Limit only towards the end the valve moves to; a run from an end position starts exactly there.
  this->position_ = direction > 0.0f ? std::min(clamp_position(position), ESTIMATE_MAX)
                                     : std::max(clamp_position(position), ESTIMATE_MIN);
}

bool CurrentBasedActuator::counts_(const Reading &reading, uint32_t now) const {
  // Taken during this run, after start_sensing_delay. Unsigned differences, so a millis() overflow does not matter;
  // only a reading exactly a multiple of 49.7 days old would look new again.
  const uint32_t taken_at = time_since(reading.time, this->start_time_);
  return taken_at <= time_since(now, this->start_time_) && taken_at > this->start_sensing_delay_;
}

float CurrentBasedActuator::tolerance_(float target) const {
  const uint32_t duration = target < this->position_ ? this->close_duration_ : this->open_duration_;
  return std::max(POSITION_TOLERANCE, MIN_RUN_MS / static_cast<float>(duration));
}

bool CurrentBasedActuator::is_at_target_() const {
  // End positions are only reached by the current falling (handled in loop()), never by the run time alone.
  switch (this->motion_) {
    case Motion::MOTION_OPEN:
      return this->target_ != POSITION_OPEN && this->position_ >= this->target_;
    case Motion::MOTION_CLOSE:
      return this->target_ != POSITION_CLOSED && this->position_ <= this->target_;
    case Motion::MOTION_STOP:
      return true;
  }
  return true;
}

}  // namespace esphome::current_based
