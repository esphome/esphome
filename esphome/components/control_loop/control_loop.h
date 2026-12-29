#pragma once

#include <cmath>
#include <cstdint>

#include "esphome/components/output/float_output.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/core/component.h"
#include "esphome/core/log.h"

#include "control_method.h"

namespace esphome::control_loop {

enum class LoopState : uint8_t {
  LOOP_STATE_START = 0,  // after boot, until the first valid measurement: initial output
  LOOP_STATE_AUTO,       // the controller drives the output
  LOOP_STATE_FAULT,      // measurement NaN or too old: failure output (or held)
};

/// Keeps a measured value at a setpoint by driving an output, one control step per update interval. A step writes the
/// output only when its value or the loop state changed since the last write. Each method is a platform deriving from
/// this class that owns its ControlMethod.
class ControlLoop : public PollingComponent {
 public:
  void setup() override;
  void update() override;
  void dump_config() override;
  /// After the outputs it writes, so that its start output is what they keep.
  float get_setup_priority() const override { return setup_priority::DATA - 1.0f; }

  // Configuration from code generation, before setup(). A value the method rejects (the schema checks in double,
  // the method in float) makes setup() fail; later calls are not checked.
  void set_configured_setpoint(float setpoint) { this->setpoint_ = setpoint; }
  void set_output_lowers(bool lowers) { this->lowers_ = lowers; }
  void set_output_limits(float min_output, float max_output) {
    this->config_ok_ &= this->method_->set_output_limits(min_output, max_output);
  }
  /// Output in FAULT; NAN (the default) holds the last output.
  void set_failure_output(float output) { this->failure_output_ = output; }
  void set_initial_output(float output) { this->initial_output_ = output; }
  /// FAULT if no valid measurement arrives for this long (also at boot).
  void set_sensor_timeout(uint32_t timeout_ms) { this->sensor_timeout_ms_ = timeout_ms; }

 protected:
  /// method is a member of the platform's class: not constructed yet, so only its address may be used here.
  ControlLoop(sensor::Sensor *sensor, output::FloatOutput *output, ControlMethod *method)
      : sensor_(sensor), output_(output), method_(method) {}

  virtual void dump_method_config() {}

  /// An invalid value enters FAULT at once; the step writes the output.
  void on_measurement_(float value);
  /// The transitions a step checks: timeout and the return to AUTO.
  void update_state_(bool timed_out);
  /// Logs the reason and enters FAULT.
  void enter_fault_(bool timed_out);
  void set_state_(LoopState state);
  /// Sensor name and direction, to tell loops apart in the log.
  const LogString *log_name_() const { return this->sensor_->get_log_name(); }
  const LogString *direction_() const { return this->lowers_ ? LOG_STR("lowers") : LOG_STR("raises"); }
  /// Writes the output if the value or the state changed since the last write.
  void write_output_(float value);

  sensor::Sensor *sensor_;
  output::FloatOutput *output_;
  ControlMethod *const method_;

  float setpoint_{NAN};
  float failure_output_{NAN};
  float initial_output_{0.0f};
  float measurement_{NAN};
  float output_value_{NAN};
  uint32_t sensor_timeout_ms_{0};  // 0: not configured
  uint32_t last_valid_ms_{0};      // time of the last valid measurement (or of setup)
  uint32_t last_step_ms_{0};
  uint32_t last_step_us_{0};
  uint8_t valid_count_{0};  // valid measurements since entering FAULT, saturates
  LoopState state_{LoopState::LOOP_STATE_START};
  LoopState written_state_{LoopState::LOOP_STATE_START};  // the state of the last write
  bool lowers_ : 1 {false};
  bool fresh_ : 1 {false};     // a measurement arrived since the previous step
  bool config_ok_ : 1 {true};  // false if the method rejected a parameter from code generation; read in setup()
};

}  // namespace esphome::control_loop
