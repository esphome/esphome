#include "control_loop.h"

#include <cinttypes>
#include <cmath>

#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/progmem.h"

namespace esphome::control_loop {

ESPHOME_LOG_TAG(TAG, "control_loop");

// Steps further apart than this take the time step in milliseconds: micros() wraps after about 71 minutes.
static constexpr uint32_t MAX_MICROS_STEP_MS = 60000;
// Valid measurements to leave FAULT after a NaN (after a timeout alone one is enough).
static constexpr uint8_t VALID_TO_RECOVER = 2;

// Indexed by LoopState.
PROGMEM_STRING_TABLE(LoopStateStrings, "start", "auto", "fault", "unknown");

static const LogString *loop_state_to_string(LoopState state) {
  return LoopStateStrings::get_log_str(static_cast<uint8_t>(state));
}

void ControlLoop::set_output_limits(float min_output, float max_output) {
  this->min_output_ = min_output;
  this->max_output_ = max_output;
  this->config_ok_ &= this->method_->set_output_limits(min_output, max_output);
}

void ControlLoop::setup() {
  if (!this->config_ok_) {
    // The loop never runs, so the actuator keeps this value: the failure output, or the start output with "hold".
    this->write_output_(std::isnan(this->failure_output_) ? this->initial_output_ : this->failure_output_);
    this->mark_failed(LOG_STR("Invalid controller parameters"));
    return;
  }
  this->write_output_(this->initial_output_);
  // sensor_timeout counts from here until the first valid value. Millisecond times all come from the loop clock, so a
  // measurement is never stamped later than the step that reads it.
  this->last_valid_ms_ = App.get_loop_component_start_time();
  this->last_step_ms_ = this->last_valid_ms_;
  this->last_step_us_ = micros();
  // The controller continues from the start output, however the first valid measurement comes.
  this->method_->track(NAN, NAN, this->initial_output_, 0.0f, false);
  this->sensor_->add_on_state_callback([this](float value) { this->on_measurement_(value); });
  if (this->sensor_->has_state())
    this->on_measurement_(this->sensor_->state);
}

void ControlLoop::on_measurement_(float value) {
  this->measurement_ = value;
  this->fresh_ = true;
  if (std::isfinite(value)) {
    this->last_valid_ms_ = App.get_loop_component_start_time();
    if (this->valid_count_ < VALID_TO_RECOVER)
      this->valid_count_++;
  } else if (this->state_ != LoopState::LOOP_STATE_FAULT) {
    // Here, not in the step: a valid value before the step would hide the NaN.
    this->enter_fault_(false);
  } else {
    this->valid_count_ = 0;
  }
}

void ControlLoop::update() {
  uint32_t now_ms = App.get_loop_component_start_time();
  uint32_t now_us = micros();
  uint32_t step_ms = now_ms - this->last_step_ms_;
  float dt = step_ms > MAX_MICROS_STEP_MS ? static_cast<float>(step_ms) * 1e-3f
                                          : static_cast<float>(now_us - this->last_step_us_) * 1e-6f;
  this->last_step_ms_ = now_ms;
  this->last_step_us_ = now_us;

  float y = this->measurement_;
  bool fresh = this->fresh_;
  this->fresh_ = false;
  bool timed_out = this->sensor_timeout_ms_ != 0 && now_ms - this->last_valid_ms_ > this->sensor_timeout_ms_;
  this->update_state_(timed_out);
  if (timed_out)
    y = NAN;  // too old: the controller must not learn from it (it would read the failure output as having no effect)

  float u;
  if (this->state_ == LoopState::LOOP_STATE_AUTO) {
    u = this->method_->update(y, this->setpoint_, dt, fresh);
  } else {
    // START or FAULT: the controller follows what the actuator gets, for a bumpless return.
    if (this->state_ == LoopState::LOOP_STATE_START) {
      u = this->initial_output_;
    } else {
      u = std::isnan(this->failure_output_) ? this->output_value_ : this->failure_output_;
    }
    this->method_->track(y, this->setpoint_, u, dt, fresh);
  }
  this->write_output_(u);
}

void ControlLoop::update_state_(bool timed_out) {
  // A NaN has already entered FAULT, so in START and AUTO the measurement is valid or has not come yet.
  switch (this->state_) {
    case LoopState::LOOP_STATE_START:
      if (timed_out) {
        this->enter_fault_(true);
      } else if (std::isfinite(this->measurement_)) {
        this->set_state_(LoopState::LOOP_STATE_AUTO);
      }
      break;
    case LoopState::LOOP_STATE_AUTO:
      if (timed_out)
        this->enter_fault_(true);
      break;
    case LoopState::LOOP_STATE_FAULT:
      // Not before the failure output was written once: a NaN between two steps still reaches the actuator.
      if (!timed_out && this->valid_count_ >= VALID_TO_RECOVER && this->written_state_ == LoopState::LOOP_STATE_FAULT)
        this->set_state_(LoopState::LOOP_STATE_AUTO);
      break;
  }
}

void ControlLoop::enter_fault_(bool timed_out) {
  ESP_LOGW(TAG, "[%s %s] Measurement %s%s", LOG_STR_ARG(this->log_name_()), LOG_STR_ARG(this->direction_()),
           timed_out ? LOG_STR_LITERAL("timed out") : LOG_STR_LITERAL("invalid"),
           this->state_ == LoopState::LOOP_STATE_START ? LOG_STR_LITERAL(" before the controller took over")
                                                       : LOG_STR_LITERAL(""));
  // Only late (the last value was valid, or none came): one new value is enough to recover; after a NaN two.
  this->valid_count_ = timed_out ? VALID_TO_RECOVER - 1 : 0;
  this->set_state_(LoopState::LOOP_STATE_FAULT);
}

void ControlLoop::set_state_(LoopState state) {
  ESP_LOGI(TAG, "[%s %s] State %s -> %s", LOG_STR_ARG(this->log_name_()), LOG_STR_ARG(this->direction_()),
           LOG_STR_ARG(loop_state_to_string(this->state_)), LOG_STR_ARG(loop_state_to_string(state)));
  this->state_ = state;
  if (state == LoopState::LOOP_STATE_FAULT) {
    this->status_set_warning(LOG_STR("No valid measurement"));
  } else {
    this->status_clear_warning();
  }
}

void ControlLoop::write_output_(float value) {
  // An unchanged value is not sent again: on a bus output it would only queue behind (or replace) the pending write.
  // A state change is always written, so that FAULT sends its output once even if it equals the last one.
  if (value == this->output_value_ && this->state_ == this->written_state_)
    return;
  // Stored first: set_level() may run actions that publish a measurement and change the state.
  this->output_value_ = value;
  this->written_state_ = this->state_;
  this->output_->set_level(value);
}

void ControlLoop::dump_config() {
  // Values that may be missing, as text: a value, or what happens instead (formats and texts stay in flash).
  char failure[16], timeout[24];
  if (std::isnan(this->failure_output_)) {
    buf_append_str(failure, sizeof(failure), 0, "hold");
  } else {
    buf_append_printf(failure, sizeof(failure), 0, "%.1f%%", this->failure_output_ * 100.0f);
  }
  if (this->sensor_timeout_ms_ == 0) {
    buf_append_str(timeout, sizeof(timeout), 0, "none");
  } else {
    buf_append_printf(timeout, sizeof(timeout), 0, "%" PRIu32 " ms", this->sensor_timeout_ms_);
  }
  ESP_LOGCONFIG(TAG,
                "Control loop '%s %s':\n"
                "  Output limits: %.1f%% .. %.1f%%\n"
                "  Initial output: %.1f%%\n"
                "  Failure output: %s\n"
                "  Setpoint: %g\n"
                "  Sensor timeout: %s",
                LOG_STR_ARG(this->log_name_()), LOG_STR_ARG(this->direction_()), this->min_output_ * 100.0f,
                this->max_output_ * 100.0f, this->initial_output_ * 100.0f, failure, this->setpoint_, timeout);
  this->dump_method_config();
  LOG_UPDATE_INTERVAL(this);
  LOG_SENSOR("  ", "Sensor", this->sensor_);
}

}  // namespace esphome::control_loop
