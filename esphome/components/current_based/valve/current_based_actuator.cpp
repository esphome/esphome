#include "current_based_actuator.h"

#include <algorithm>
#include <cmath>

namespace esphome::current_based {

static constexpr float POSITION_OPEN = 1.0f;
static constexpr float POSITION_CLOSED = 0.0f;
/// Commands closer than this to the current position do not start a run.
static constexpr float POSITION_TOLERANCE = 0.01f;
/// Limits of the run-time estimate. Only the current confirms an end position: otherwise the valve would report
/// "open" or "closed" (and fire on_open/on_closed) while the motor still runs towards the end switch.
static constexpr float ESTIMATE_MIN = 0.01f;
static constexpr float ESTIMATE_MAX = 0.99f;
/// Interval for publishing the position while moving.
static constexpr uint32_t PROGRESS_INTERVAL_MS = 1000;

static float clamp_position(float position) { return std::min(std::max(position, POSITION_CLOSED), POSITION_OPEN); }

static bool is_end_position(float position) { return position == POSITION_OPEN || position == POSITION_CLOSED; }

void CurrentBasedActuator::set_position(float position) {
  // A restored state may hold NaN; std::min/std::max would pass it on.
  this->position_ = std::isnan(position) ? 0.5f : clamp_position(position);
  this->end_confirmed_ = false;
}

Step CurrentBasedActuator::stop(uint32_t now) {
  this->rolled_back_ = false;
  Step step{this->motion_};
  step.run_ms = now - this->start_time_;
  this->start_(now, Motion::MOTION_STOP);
  step.publish = Publish::PUBLISH_STATE;
  return step;
}

Step CurrentBasedActuator::toggle(uint32_t now) {
  if (this->motion_ != Motion::MOTION_STOP)
    return this->stop(now);
  this->rolled_back_ = false;
  Step step{this->motion_};
  if (this->position_ == POSITION_CLOSED || this->last_motion_ == Motion::MOTION_CLOSE) {
    this->target_ = POSITION_OPEN;
    this->start_(now, Motion::MOTION_OPEN);
  } else {
    this->target_ = POSITION_CLOSED;
    this->start_(now, Motion::MOTION_CLOSE);
  }
  return step;
}

Step CurrentBasedActuator::move_to(uint32_t now, float target) {
  this->rolled_back_ = false;
  target = clamp_position(target);
  this->recompute_position_(now);
  const bool end = is_end_position(target);
  if (std::fabs(this->position_ - target) < POSITION_TOLERANCE) {
    if (!end) {
      // Already there. While moving, a command to the current position means: stay here.
      if (this->motion_ != Motion::MOTION_STOP)
        return this->stop(now);
      return Step{this->motion_};
    }
    // An end position counts as reached only when the current confirmed it. Otherwise drive into the end switch:
    // that is what corrects a drifted or restored position.
    if (this->motion_ == Motion::MOTION_STOP && this->end_confirmed_)
      return Step{this->motion_};
  }
  Step step{this->motion_};
  this->target_ = target;
  Motion motion;
  if (end) {
    motion = target == POSITION_OPEN ? Motion::MOTION_OPEN : Motion::MOTION_CLOSE;
  } else {
    motion = target < this->position_ ? Motion::MOTION_CLOSE : Motion::MOTION_OPEN;
  }
  this->start_(now, motion);
  return step;
}

Step CurrentBasedActuator::rollback(uint32_t now) {
  if (this->motion_ != Motion::MOTION_STOP || !this->can_roll_back())
    return Step{this->motion_};
  // Only once: if the way back is blocked too, the valve stays where it is instead of reversing again and again.
  this->rolled_back_ = true;
  Step step{this->motion_};
  if (this->last_motion_ == Motion::MOTION_OPEN) {
    this->target_ = clamp_position(this->position_ - this->obstacle_rollback_);
    this->start_(now, Motion::MOTION_CLOSE);
  } else {
    this->target_ = clamp_position(this->position_ + this->obstacle_rollback_);
    this->start_(now, Motion::MOTION_OPEN);
  }
  return step;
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
  const uint32_t run_ms = now - this->start_time_;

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
    step.event = towards_end && estimate_at_end ? Event::EVENT_END_NOT_DETECTED : Event::EVENT_MAX_DURATION;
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
    }
    step.publish = Publish::PUBLISH_STATE;
    return step;
  }

  if (now - this->last_publish_time_ > PROGRESS_INTERVAL_MS) {
    this->last_publish_time_ = now;
    step.publish = Publish::PUBLISH_PROGRESS;
  }
  return step;
}

void CurrentBasedActuator::start_(uint32_t now, Motion motion) {
  if (motion == this->motion_)
    return;
  this->recompute_position_(now);
  this->motion_ = motion;
  if (motion != Motion::MOTION_STOP) {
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
  const uint32_t elapsed = now - this->last_recompute_time_;
  this->last_recompute_time_ = now;
  if (duration == 0)
    return;
  const float position = this->position_ + direction * static_cast<float>(elapsed) / static_cast<float>(duration);
  // Limit only towards the end the valve moves to; a run from an end position starts exactly there.
  this->position_ = direction > 0.0f ? std::min(clamp_position(position), ESTIMATE_MAX)
                                     : std::max(clamp_position(position), ESTIMATE_MIN);
}

bool CurrentBasedActuator::counts_(const Reading &reading, uint32_t now) const {
  // Taken during this run, after start_sensing_delay. Unsigned differences, so a millis() overflow does not matter;
  // only a reading exactly a multiple of 49.7 days old would look new again.
  const uint32_t taken_at = reading.time - this->start_time_;
  return taken_at <= now - this->start_time_ && taken_at > this->start_sensing_delay_;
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
