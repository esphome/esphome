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
  if (this->motion_ == Motion::MOTION_STOP)
    return step;  // not published: on_closed with a stop would call itself endlessly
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
  this->recompute_position_(now);
  target = clamp_position(target);
  const float limited = limit_target(target);
  // An unconfirmed end position still drives into the end switch: that corrects a drifted or restored position.
  if ((this->is_near_(target) || this->is_near_(limited)) && (!is_end_position(target) || this->end_confirmed_)) {
    // While moving, a command to the current position means: stay here.
    return this->motion_ == Motion::MOTION_STOP ? Step{this->motion_} : this->stop(now);
  }
  this->target_ = limited;
  const bool closing = limited < this->position_ || limited == POSITION_CLOSED;
  return this->run_(now, closing ? Motion::MOTION_CLOSE : Motion::MOTION_OPEN);
}

Step CurrentBasedActuator::loop(uint32_t now, Reading open, Reading close, bool stop_at_target) {
  Step step{this->motion_};
  if (this->motion_ == Motion::MOTION_STOP)
    return step;
  this->recompute_position_(now);

  const bool opening = this->motion_ == Motion::MOTION_OPEN;
  const Reading &reading = opening ? open : close;
  const Reading &other = opening ? close : open;
  const float moving =
      opening ? this->config.open_moving_current_threshold : this->config.close_moving_current_threshold;
  const float obstacle =
      opening ? this->config.open_obstacle_current_threshold : this->config.close_obstacle_current_threshold;
  const float other_moving =
      opening ? this->config.close_moving_current_threshold : this->config.open_moving_current_threshold;
  const uint32_t run_ms = time_since(now, this->start_time_);

  // The current is only judged after start_sensing_delay, and only by readings taken after it: an older reading may
  // be from before the run (or idle), and the inrush current may exceed the obstacle threshold.
  if (run_ms > this->config.start_sensing_delay) {
    if (this->config.malfunction_detection && this->counts_(other, now) && other.value > other_moving) {
      step.event = Event::EVENT_MALFUNCTION;
    } else if (!this->counts_(reading, now)) {
      // A slow sensor may still deliver a reading, a stuck one does not.
      if (run_ms - this->config.start_sensing_delay > this->config.sensor_timeout || run_ms > this->config.max_duration)
        step.event = Event::EVENT_NO_READING;
    } else if (std::isnan(reading.value)) {
      step.event = Event::EVENT_NAN_READING;
    } else if (!this->no_current_ && time_since(now, reading.time) > this->config.sensor_timeout) {
      // Not after a reading without current: a sensor that reports only changes has nothing more to say.
      step.event = Event::EVENT_NO_READING;
    } else if (reading.value > obstacle) {
      step.event = Event::EVENT_BLOCKED;
    } else if (reading.value <= moving) {
      if (!this->no_current_) {
        this->no_current_ = true;
        this->no_current_since_ = reading.time;
      }
      // Sensors publish one after the other: first see that the other circuit carries no current either, by a reading
      // that is not older. A silent sensor does not delay the end for long.
      const uint32_t no_current_for = time_since(now, this->no_current_since_);
      if (!this->config.malfunction_detection ||
          (this->counts_(other, now) && !std::isnan(other.value) && time_since(now, other.time) <= no_current_for) ||
          no_current_for > this->config.sensor_timeout || run_ms > this->config.max_duration)
        step.event = Event::EVENT_END_REACHED;
    } else {
      this->no_current_ = false;
    }
  }
  if (step.event == Event::EVENT_NONE) {
    const bool towards_end = is_end_position(this->target_);
    if (run_ms > this->config.max_duration) {
      // If the run time says the end is reached, take it as confirmed: a repeated command must not run the motor again.
      const bool at_end = opening ? this->position_ >= ESTIMATE_MAX : this->position_ <= ESTIMATE_MIN;
      step.event = towards_end && at_end ? Event::EVENT_END_NOT_DETECTED : Event::EVENT_MAX_DURATION;
    } else if (stop_at_target && !towards_end && !this->no_current_ &&
               (opening ? this->position_ >= this->target_ : this->position_ <= this->target_)) {
      step.event = Event::EVENT_TARGET_REACHED;
    }
  }

  if (step.event != Event::EVENT_NONE) {
    step.run_ms = run_ms;
    this->start_(now, Motion::MOTION_STOP);
    if (step.event == Event::EVENT_END_REACHED || step.event == Event::EVENT_END_NOT_DETECTED ||
        step.event == Event::EVENT_BLOCKED)
      this->stopping_ = Motion::MOTION_STOP;  // it does not move on while the stop action runs
    if (step.event == Event::EVENT_END_REACHED || step.event == Event::EVENT_END_NOT_DETECTED) {
      this->position_ = opening ? POSITION_OPEN : POSITION_CLOSED;
      this->end_confirmed_ = true;
    } else if (step.event == Event::EVENT_BLOCKED && this->config.obstacle_rollback != 0.0f && !this->rolled_back_) {
      // Only once: if the way back is blocked too, the valve stays where it is instead of reversing again and again.
      this->rolled_back_ = true;
      const float rollback = opening ? -this->config.obstacle_rollback : this->config.obstacle_rollback;
      this->target_ = std::clamp(this->position_ + rollback, ESTIMATE_MIN, ESTIMATE_MAX);
      // Not if the valve is already closer to the end than the estimate can tell.
      if (opening ? this->target_ < this->position_ : this->target_ > this->position_)
        this->waiting_ = opening ? Motion::MOTION_CLOSE : Motion::MOTION_OPEN;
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
  return this->standstill_known_ && stopped_for < this->config.direction_change_wait_time
             ? this->config.direction_change_wait_time - stopped_for
             : 0;
}

Step CurrentBasedActuator::start_waiting(uint32_t now) {
  Step step{this->motion_};
  if (this->is_waiting())
    this->start_(now, this->waiting_);
  return step;
}

void CurrentBasedActuator::action_done(uint32_t now) {
  this->advance_(now, this->stopping_);
  this->stopping_ = Motion::MOTION_STOP;
  this->standstill_known_ = true;
  this->start_time_ = now;
  this->last_publish_time_ = now;
}

Step CurrentBasedActuator::run_(uint32_t now, Motion motion) {
  Step step{this->motion_};
  if (this->motion_ != Motion::MOTION_STOP && this->motion_ != motion) {
    this->start_(now, Motion::MOTION_STOP);
    this->waiting_ = motion;
    step.publish = Publish::PUBLISH_STATE;
  } else if (this->hold_ || (this->last_motion_ != motion && this->wait_left(now) > 0)) {
    this->waiting_ = motion;
  } else {
    this->start_(now, motion);
  }
  return step;
}

void CurrentBasedActuator::start_(uint32_t now, Motion motion) {
  if (motion == this->motion_)
    return;
  // A run does not end before its action was done: the time that one blocked is not run time.
  if (this->motion_ != Motion::MOTION_STOP)
    now = this->start_time_ + time_since(now, this->start_time_);
  this->recompute_position_(now);
  this->start_position_ = this->position_;
  const Motion stopping = motion == Motion::MOTION_STOP ? this->motion_ : Motion::MOTION_STOP;
  this->stopping_ = Motion::MOTION_STOP;
  this->motion_ = motion;
  this->waiting_ = Motion::MOTION_STOP;
  if (motion != Motion::MOTION_STOP) {
    this->last_motion_ = motion;
    this->end_confirmed_ = false;
    this->no_current_ = false;
  }
  this->action_done(now);
  this->stopping_ = stopping;
}

void CurrentBasedActuator::recompute_position_(uint32_t now) { this->advance_(now, this->motion_); }

void CurrentBasedActuator::advance_(uint32_t now, Motion motion) {
  if (motion == Motion::MOTION_STOP)
    return;
  const bool opening = motion == Motion::MOTION_OPEN;
  // From the start of the run, not from the last call: many small steps would add up their rounding errors.
  const float moved = static_cast<float>(time_since(now, this->start_time_)) /
                      static_cast<float>(opening ? this->config.open_duration : this->config.close_duration);
  // Limit only towards the end the valve moves to; a run from an end position starts exactly there.
  this->position_ = opening ? std::min(this->start_position_ + moved, ESTIMATE_MAX)
                            : std::max(this->start_position_ - moved, ESTIMATE_MIN);
}

bool CurrentBasedActuator::counts_(const Reading &reading, uint32_t now) const {
  // Taken during this run, after start_sensing_delay. Unsigned differences, so a millis() overflow does not matter.
  const uint32_t taken_at = time_since(reading.time, this->start_time_);
  return taken_at <= time_since(now, this->start_time_) && taken_at > this->config.start_sensing_delay;
}

bool CurrentBasedActuator::is_near_(float target) const {
  const uint32_t duration = target < this->position_ ? this->config.close_duration : this->config.open_duration;
  const float tolerance = std::max(POSITION_TOLERANCE, MIN_RUN_MS / static_cast<float>(duration));
  return std::fabs(this->position_ - target) < tolerance;
}

}  // namespace esphome::current_based
