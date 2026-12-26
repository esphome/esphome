#pragma once

#include <cstdint>

#include "esphome/components/adrc_loop/adrc.h"
#include "esphome/components/control_loop/control_loop.h"

namespace esphome::adrc_loop {

/// A control loop with a first-order ADRC (platform adrc_loop of control_loop).
class ADRCLoop final : public control_loop::ControlLoop {
 public:
  ADRCLoop(sensor::Sensor *sensor, output::FloatOutput *output) : ControlLoop(sensor, output, &this->adrc_) {}

  /// b0 with sign (dy/dt per unit of output), wc and wo in 1/s; see ADRC::set_gains(). Code generation only, like the
  /// setters below: a value the core rejects makes the component fail in setup() (see ControlLoop::config_ok_).
  void set_gains(float b0, float wc, float wo) { this->config_ok_ &= this->adrc_.set_gains(b0, wc, wo); }
  /// Dead time of the plant in slots of slot_time seconds (the update interval); the buffer of `slots` floats is a
  /// static array from code generation.
  void set_delay(float *buffer, uint16_t slots, float slot_time) {
    this->config_ok_ &= this->adrc_.set_input_delay(buffer, slots, slot_time);
  }

 protected:
  void dump_method_config() override;

  ADRC adrc_;
};

}  // namespace esphome::adrc_loop
