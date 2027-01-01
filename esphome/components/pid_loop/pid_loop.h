#pragma once

#include "esphome/components/control_loop/control_loop.h"
#include "esphome/components/pid_loop/pid.h"

namespace esphome::pid_loop {

/// A control loop with a PID controller (platform pid_loop of control_loop).
class PIDLoop final : public control_loop::ControlLoop {
 public:
  PIDLoop(sensor::Sensor *sensor, output::FloatOutput *output) : ControlLoop(sensor, output, &this->pid_) {}

  /// Gains with sign (negative if a larger output lowers the measurement); see PID::set_gains(). Code generation only:
  /// a value the core rejects makes the component fail in setup() instead of running with the core's placeholder
  /// gains. The schema cannot catch all of them, as it checks in double (kp 1e-50 is 0 in float).
  void set_gains(float kp, float ki, float kd, float tf) { this->config_ok_ &= this->pid_.set_gains(kp, ki, kd, tf); }
  void set_max_dt(float max_dt) { this->config_ok_ &= this->pid_.set_max_dt(max_dt); }

 protected:
  void dump_method_config() override;

  PID pid_;
};

}  // namespace esphome::pid_loop
