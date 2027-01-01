#pragma once

namespace esphome::control_loop {

/// What every control method provides to the loop. No ESPHome includes, no allocation and no blocking in any call.
class ControlMethod {
 public:
  /// One control step. y: measurement, r: setpoint, dt: seconds since the previous call (ignored if <= 0 or not
  /// finite), fresh: false if y is the same sample as before. Holds the output if y or r is not finite. Returns the
  /// output within the limits.
  virtual float update(float y, float r, float dt, bool fresh) = 0;
  /// The output is set elsewhere (u_applied); the next update() continues from it.
  virtual void track(float y, float r, float u_applied, float dt, bool fresh) = 0;
  /// Returns false and changes nothing unless both limits are finite and u_min < u_max.
  virtual bool set_output_limits(float u_min, float u_max) = 0;

 protected:
  // Not deleted through this class: no virtual destructor, which keeps it out of the vtable.
  ~ControlMethod() = default;
};

}  // namespace esphome::control_loop
