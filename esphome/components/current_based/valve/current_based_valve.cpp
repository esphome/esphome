#include "current_based_valve.h"
#include "esphome/core/application.h"
#include "esphome/core/log.h"

#include <cfloat>
#include <cmath>

namespace esphome::current_based {

ESPHOME_LOG_TAG(TAG, "current_based.valve");

/// A run that waits for its start: a rollback or a change of direction.
static constexpr uint32_t START_TIMEOUT_ID = 0;

using namespace esphome::valve;

/// Commands, readings and the loop take the start time of the running loop or scheduler call. It never goes back, so
/// a reading is never later than the time it is judged at. Only the end of an action is taken from millis().
static uint32_t now() { return App.get_loop_component_start_time(); }

ValveTraits CurrentBasedValve::get_traits() {
  auto traits = ValveTraits();
  traits.set_supports_stop(true);
  traits.set_supports_position(true);
  traits.set_supports_toggle(true);
  traits.set_is_assumed_state(false);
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
  // No run after a restart without a command. One may already have come, from on_boot or from a state callback of the
  // restored position; that run needs the loop.
  if (this->actuator_.motion() == Motion::MOTION_STOP)
    this->disable_loop();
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
    restore->apply(this);
  } else {
    this->position = this->actuator_.position();
  }
}

void CurrentBasedValve::loop() { this->update_(); }

void CurrentBasedValve::update_() {
  const Reading open{this->open_sensor_->get_state(), this->open_reading_time_};
  const Reading close{this->close_sensor_->get_state(), this->close_reading_time_};
  this->apply_(this->actuator_.loop(now(), open, close));
}

void CurrentBasedValve::on_reading_() {
  // While apply_() runs (a trigger's action published a reading), the next loop judges it.
  if (this->apply_depth_ == 0 && this->actuator_.motion() != Motion::MOTION_STOP)
    this->update_();
}

void CurrentBasedValve::control(const ValveCall &call) {
  this->restore_position_();
  if (call.get_stop()) {
    this->apply_(this->actuator_.stop(now()));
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
  // Triggers, state callbacks (on_open, on_closed, other listeners) and the malfunction action may issue a new
  // command, which re-enters apply_(). So everything after them reads the actuator afresh.
  this->apply_depth_++;
  const Motion motion = this->actuator_.motion();
  if (motion != step.from) {
    const bool was_waiting = this->actuator_.is_waiting();
    this->fire_motion_(motion);
    if (was_waiting && !this->actuator_.is_waiting()) {
      ESP_LOGD(TAG, "'%s' - Change of direction replaced by a command from the stop action",
               LOG_STR_ARG(this->get_log_name()));
    }
  }

  this->log_event_(step);

  this->sync_state_();
  if (step.publish != Publish::PUBLISH_NONE) {
    this->publish_state(step.publish == Publish::PUBLISH_STATE);
  } else if (this->actuator_.motion() != step.from && this->position != VALVE_OPEN && this->position != VALVE_CLOSED) {
    // The start of a run, so it shows as opening or closing at once. Not from an end position: on_open and on_closed
    // fire on every publish at an end position; the first progress publish follows once the estimate has left it.
    this->publish_state(false);
  }

#ifdef USE_CURRENT_BASED_MALFUNCTION_TRIGGER
  if (step.event == Event::EVENT_MALFUNCTION && this->on_malfunction_ != nullptr)
    this->on_malfunction_();
#endif
  // A command may replace the waiting run; then the timeout finds nothing to start, or a new one takes its place.
  if (this->actuator_.is_waiting()) {
    this->set_timeout(START_TIMEOUT_ID, this->actuator_.wait_left(now()), [this]() {
      if (this->actuator_.is_waiting() && this->actuator_.is_rollback()) {
        ESP_LOGD(TAG, "'%s' - Rollback", LOG_STR_ARG(this->get_log_name()));
      }
      this->apply_(this->actuator_.start_waiting(now()));
    });
  }

  // Before setup() (a command from on_boot) the loop stays as it is: disable_loop() would skip setup().
  if (this->is_ready()) {
    if (this->actuator_.motion() == Motion::MOTION_STOP) {
      this->disable_loop();
    } else {
      this->enable_loop();
    }
  }
  this->apply_depth_--;
}

void CurrentBasedValve::sync_state_() {
  // The actuator holds the position. Writing valve.position from a lambda has no effect, unlike in the cover.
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

void CurrentBasedValve::fire_motion_(Motion motion) {
  switch (motion) {
    case Motion::MOTION_OPEN:
      this->fire_(this->open_action_);
      break;
    case Motion::MOTION_CLOSE:
      this->fire_(this->close_action_);
      break;
    case Motion::MOTION_STOP:
      this->fire_(this->stop_action_);
      break;
  }
}

void CurrentBasedValve::fire_(TriggerTarget<> action) {
  // As in the cover: a new command ends the actions still running from the previous one. A stop action must therefore
  // switch off both relays without delays, and before any step that may command this valve: the steps after such a
  // command either do not run, or switch off the relay that the command has just switched on.
  this->prev_command_action_.stop_action();
  this->prev_command_action_ = action;
  const uint8_t fire_count = ++this->fire_count_;
  action.trigger();
  // Not if the action sent a command that fired another one: that one has set the time.
  if (fire_count == this->fire_count_)
    this->actuator_.action_done(millis());
}

void CurrentBasedValve::log_event_(const Step &step) {
  [[maybe_unused]] const bool opening = step.from == Motion::MOTION_OPEN;
  switch (step.event) {
    case Event::EVENT_OPEN_REACHED:
    case Event::EVENT_CLOSED_REACHED:
      ESP_LOGD(TAG, "'%s' - %s position reached after %.1fs", LOG_STR_ARG(this->get_log_name()),
               step.event == Event::EVENT_OPEN_REACHED ? LOG_STR_LITERAL("Open") : LOG_STR_LITERAL("Close"),
               step.run_ms / 1e3f);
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
      ESP_LOGD(TAG, "'%s' - Max duration reached", LOG_STR_ARG(this->get_log_name()));
      break;
    case Event::EVENT_END_NOT_DETECTED:
      ESP_LOGW(TAG, "'%s' - Max duration reached, current stayed above the moving threshold",
               LOG_STR_ARG(this->get_log_name()));
      break;
    case Event::EVENT_NO_READING:
      ESP_LOGW(TAG,
               "'%s' - No current reading during %s (missing, or none for %.1fs), stopped. Check the sensor's update "
               "interval and filters that hold readings back, such as delta or throttle",
               LOG_STR_ARG(this->get_log_name()), opening ? LOG_STR_LITERAL("opening") : LOG_STR_LITERAL("closing"),
               this->actuator_.get_sensor_timeout() / 1e3f);
      break;
    case Event::EVENT_NONE:
    case Event::EVENT_TARGET_REACHED:
      break;
  }
}

void CurrentBasedValve::dump_config() {
  const auto &a = this->actuator_;
  LOG_VALVE("", "Current Based Valve", this);
  LOG_SENSOR("  ", "Open Sensor", this->open_sensor_);
  LOG_SENSOR("  ", "Close Sensor", this->close_sensor_);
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
                a.get_open_moving_current_threshold(), a.get_close_moving_current_threshold(),
                a.get_open_duration() / 1e3f, a.get_close_duration() / 1e3f, a.get_obstacle_rollback() * 100,
                a.get_start_sensing_delay() / 1e3f, a.get_direction_change_wait_time() / 1e3f,
                a.get_max_duration() / 1e3f, a.get_sensor_timeout() / 1e3f, YESNO(a.get_malfunction_detection()));
  if (a.get_open_obstacle_current_threshold() != FLT_MAX) {
    ESP_LOGCONFIG(TAG, "  Open obstacle current threshold: %.3f", a.get_open_obstacle_current_threshold());
  }
  if (a.get_close_obstacle_current_threshold() != FLT_MAX) {
    ESP_LOGCONFIG(TAG, "  Close obstacle current threshold: %.3f", a.get_close_obstacle_current_threshold());
  }
}

}  // namespace esphome::current_based
