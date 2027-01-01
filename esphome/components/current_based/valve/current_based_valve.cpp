#include "current_based_valve.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

#include <cfloat>
#include <cmath>

namespace esphome::current_based {

ESPHOME_LOG_TAG(TAG, "current_based.valve");

using namespace esphome::valve;

/// Fast enough to stop the motor in time (DEFAULT_LOOP_INTERVAL in core/config.py).
static constexpr uint32_t DEFAULT_LOOP_INTERVAL_MS = 16;
/// Time between two stop actions while another component holds up the setup.
static constexpr uint32_t SETUP_STOP_INTERVAL_MS = 1000;

/// Commands, readings and the loop take the start time of the running loop or scheduler call. It never goes back, so
/// a reading is never later than the time it is judged at. Only the end of an action is taken from millis().
static uint32_t now() { return App.get_loop_component_start_time(); }

ValveTraits CurrentBasedValve::get_traits() {
  auto traits = ValveTraits();
  traits.set_supports_stop(true);
  traits.set_supports_position(true);
  traits.set_supports_toggle(true);
  return traits;
}

void CurrentBasedValve::setup() {
  // Each reading is judged as it arrives, so an end position or obstacle is seen without waiting for the next loop.
  this->open_sensor_->add_on_state_callback([this](float) {
    this->open_reading_time_ = now();
    this->on_reading_();
  });
  this->close_sensor_->add_on_state_callback([this](float) {
    this->close_reading_time_ = now();
    this->on_reading_();
  });
  this->restore_position_();
  this->high_freq_.start();  // until the stop action after the setup has run
}

void CurrentBasedValve::restore_position_() {
  if (this->restored_)
    return;
  this->restored_ = true;
  // Also sets up saving the state.
  auto restore = this->restore_state_();
  if (restore.has_value()) {
    // The actuator first: apply() publishes, and a state callback may answer with a command.
    this->actuator_.set_position(restore->position);
    restore->position = this->actuator_.position();  // without NaN
    restore->apply(this);
  } else {
    this->position = this->actuator_.position();
  }
}

void CurrentBasedValve::loop() {
  if (!this->started_) {
    if (!App.is_setup_complete()) {
      // Another component holds up the setup, maybe for long: switch off the relays that are set up already.
      // Repeatedly, because more relays may be set up before the next component that holds it up.
      if (this->setup_stop_time_ == 0 || now() - this->setup_stop_time_ >= SETUP_STOP_INTERVAL_MS) {
        this->setup_stop_time_ = now();
        this->fire_(Motion::MOTION_STOP, true);
      }
      return;
    }
    // A relay may still be on, for example one that restores its state. A command that came before this has waited for
    // the sensors and the relays.
    this->fire_(Motion::MOTION_STOP);
    this->started_ = true;
    this->apply_(Step{this->actuator_.motion()});
    return;
  }
  this->step_actuator_(true);
}

void CurrentBasedValve::step_actuator_(bool stop_at_target) {
  const Reading open{this->open_sensor_->get_state(), this->open_reading_time_};
  const Reading close{this->close_sensor_->get_state(), this->close_reading_time_};
  this->apply_(this->actuator_.loop(now(), open, close, stop_at_target));
}

void CurrentBasedValve::on_reading_() {
  // Also safe if an action publishes the reading: a run that has just started judges nothing yet.
  // The target is left to loop(): the other sensor may publish next and show a malfunction.
  if (this->actuator_.motion() != Motion::MOTION_STOP)
    this->step_actuator_(false);
}

void CurrentBasedValve::control(const ValveCall &call) {
  this->restore_position_();
  // The first run waits until its timeout has run the stop action: the one after the restart does not reach a relay
  // whose connection was not up yet.
  this->actuator_.set_hold(!this->relays_known_);
  if (call.get_stop()) {
    const Step step = this->actuator_.stop(now());
    this->apply_(step);
    // A relay may be on although the valve stands still. Not while the stop action runs: with a valve.stop in it, it
    // would call itself endlessly.
    if (step.from == Motion::MOTION_STOP && this->is_ready() && !this->stop_running_) {
      this->fire_(Motion::MOTION_STOP, true);
      this->apply_(Step{this->actuator_.motion()});  // a command from the stop action waits from now on
    }
  }
  if (call.get_toggle().has_value()) {
    this->apply_(this->actuator_.toggle(now()));
  }
  auto position = call.get_position();
  if (position.has_value()) {
    if (std::isnan(*position)) {
      ESP_LOGW(TAG, "'%s' - Position is not a number, command ignored", LOG_STR_ARG(this->get_log_name()));
      return;
    }
    this->apply_(this->actuator_.move_to(now(), *position));
  }
}

void CurrentBasedValve::apply_(const Step &step) {
  // Triggers and state callbacks may send a command that re-enters apply_(), so read the actuator afresh after them.
  const Motion motion = this->actuator_.motion();
  if (motion != step.from) {
    const bool was_waiting = this->actuator_.is_waiting();
    this->sync_state_();  // the actions may read the state
    this->fire_(motion);
    if (was_waiting && !this->actuator_.is_waiting()) {
      ESP_LOGD(TAG, "'%s' - Waiting run replaced by a command from the stop action", LOG_STR_ARG(this->get_log_name()));
    }
  }

  this->log_event_(step);

  this->sync_state_();
  if (step.publish != Publish::PUBLISH_NONE) {
    this->publish_state(step.publish == Publish::PUBLISH_STATE);
  } else if (this->actuator_.motion() != step.from && this->position != VALVE_OPEN && this->position != VALVE_CLOSED) {
    // Show the start of a run at once, but not from an end position: on_open/on_closed fire on every publish there.
    this->publish_state(false);
  }

#ifdef USE_CURRENT_BASED_MALFUNCTION_TRIGGER
  if (step.event == Event::EVENT_MALFUNCTION && this->on_malfunction_ != nullptr)
    this->on_malfunction_();
#endif
  // A command may replace the waiting run; then the timeout finds nothing to start, or a new one takes its place.
  if (this->started_ && this->actuator_.is_waiting()) {
    this->set_timeout(START_TIMEOUT_ID, this->actuator_.wait_left(now()), [this]() {
      if (this->actuator_.is_waiting() && !this->relays_known_) {
        this->fire_(Motion::MOTION_STOP);
        this->apply_(Step{this->actuator_.motion()});  // waits for direction_change_wait_time
        return;
      }
      if (this->actuator_.is_waiting() && this->actuator_.is_rollback()) {
        ESP_LOGD(TAG, "'%s' - Rollback", LOG_STR_ARG(this->get_log_name()));
      }
      this->apply_(this->actuator_.start_waiting(now()));
    });
  }

  if (this->started_) {
    const bool moving = this->actuator_.motion() != Motion::MOTION_STOP;
    // A raised loop_interval must not delay the stop at the target or after a timeout.
    this->high_freq_.set(moving && App.get_loop_interval() > DEFAULT_LOOP_INTERVAL_MS);
    if (moving) {
      this->enable_loop();
    } else {
      this->disable_loop();
    }
  }
}

void CurrentBasedValve::sync_state_() {
  // The actuator holds the position; one written from a lambda is overwritten.
  this->position = this->actuator_.position();
  switch (this->actuator_.motion()) {
    case Motion::MOTION_OPEN:
      this->current_operation = VALVE_OPERATION_OPENING;
      break;
    case Motion::MOTION_CLOSE:
      this->current_operation = VALVE_OPERATION_CLOSING;
      break;
    case Motion::MOTION_STOP:
      this->current_operation = VALVE_OPERATION_IDLE;
      break;
  }
}

void CurrentBasedValve::fire_(Motion motion, bool if_idle) {
  // Ends the actions still running from the previous command, so a stop action must switch off both relays first.
  if (!if_idle)
    this->prev_command_action_.stop_action();
  const TriggerTarget<> action = motion == Motion::MOTION_OPEN    ? this->open_action_
                                 : motion == Motion::MOTION_CLOSE ? this->close_action_
                                                                  : this->stop_action_;
  this->prev_command_action_ = action;
  const uint8_t fire_count = ++this->fire_count_;
  const bool stop_running = this->stop_running_;
  this->stop_running_ = motion == Motion::MOTION_STOP;
  if (if_idle) {
    action.trigger_if_idle();
  } else {
    action.trigger();
  }
  this->stop_running_ = stop_running;
  // Not if the action sent a command that fired another one: that one has set the time.
  if (fire_count == this->fire_count_)
    this->actuator_.action_done(millis());
  // Only now: a command from within the first stop action waits as well. Not for an action that may have been left out.
  if (this->started_ && !if_idle)
    this->relays_known_ = true;
}

void CurrentBasedValve::log_event_(const Step &step) {
  [[maybe_unused]] const bool opening = step.from == Motion::MOTION_OPEN;
  switch (step.event) {
    case Event::EVENT_END_REACHED:
      ESP_LOGD(TAG, "'%s' - %s position reached after %.1fs", LOG_STR_ARG(this->get_log_name()),
               opening ? LOG_STR_LITERAL("Open") : LOG_STR_LITERAL("Close"), step.run_ms / 1e3f);
      break;
    case Event::EVENT_BLOCKED:
      ESP_LOGD(TAG, "'%s' - Obstacle detected during %s", LOG_STR_ARG(this->get_log_name()),
               opening ? LOG_STR_LITERAL("opening") : LOG_STR_LITERAL("closing"));
      break;
    case Event::EVENT_MALFUNCTION:
      ESP_LOGW(TAG, "'%s' - Malfunction during %s: current flows in the %s circuit", LOG_STR_ARG(this->get_log_name()),
               opening ? LOG_STR_LITERAL("opening") : LOG_STR_LITERAL("closing"),
               opening ? LOG_STR_LITERAL("close") : LOG_STR_LITERAL("open"));
      break;
    case Event::EVENT_MAX_DURATION:
      ESP_LOGW(TAG, "'%s' - Max duration reached", LOG_STR_ARG(this->get_log_name()));
      break;
    case Event::EVENT_END_NOT_DETECTED:
      ESP_LOGW(TAG, "'%s' - Max duration reached, current stayed above the moving threshold",
               LOG_STR_ARG(this->get_log_name()));
      break;
    case Event::EVENT_NO_READING:
      ESP_LOGW(TAG, "'%s' - No current reading during %s, stopped after %.1fs (sensor_timeout: %.1fs)",
               LOG_STR_ARG(this->get_log_name()), opening ? LOG_STR_LITERAL("opening") : LOG_STR_LITERAL("closing"),
               step.run_ms / 1e3f, this->actuator_.config.sensor_timeout / 1e3f);
      break;
    case Event::EVENT_NAN_READING:
      ESP_LOGW(TAG, "'%s' - Current reading is not a number during %s, stopped", LOG_STR_ARG(this->get_log_name()),
               opening ? LOG_STR_LITERAL("opening") : LOG_STR_LITERAL("closing"));
      break;
    case Event::EVENT_NONE:
    case Event::EVENT_TARGET_REACHED:
      break;
  }
}

void CurrentBasedValve::dump_config() {
  const auto &c = this->actuator_.config;
  LOG_VALVE("", "Current Based Valve", this);
  LOG_SUB_SENSORS(this);
  ESP_LOGCONFIG(TAG,
                "  Open moving current threshold: %.3f\n"
                "  Close moving current threshold: %.3f\n"
                "  Open duration: %.1fs\n"
                "  Close duration: %.1fs\n"
                "  Obstacle rollback: %.1f%%\n"
                "  Start sensing delay: %.1fs\n"
                "  Direction change wait time: %.1fs\n"
                "  Max duration: %.1fs\n"
                "  Sensor timeout: %.1fs\n"
                "  Malfunction detection: %s",
                c.open_moving_current_threshold, c.close_moving_current_threshold, c.open_duration / 1e3f,
                c.close_duration / 1e3f, c.obstacle_rollback * 100, c.start_sensing_delay / 1e3f,
                c.direction_change_wait_time / 1e3f, c.max_duration / 1e3f, c.sensor_timeout / 1e3f,
                YESNO(c.malfunction_detection));
  if (c.open_obstacle_current_threshold != FLT_MAX) {
    ESP_LOGCONFIG(TAG, "  Open obstacle current threshold: %.3f", c.open_obstacle_current_threshold);
  }
  if (c.close_obstacle_current_threshold != FLT_MAX) {
    ESP_LOGCONFIG(TAG, "  Close obstacle current threshold: %.3f", c.close_obstacle_current_threshold);
  }
}

}  // namespace esphome::current_based
