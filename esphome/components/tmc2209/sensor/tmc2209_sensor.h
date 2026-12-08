#pragma once

#include "esphome/components/sensor/sensor.h"
#include "esphome/components/tmc2209/tmc2209.h"
#include "esphome/core/component.h"

namespace esphome::tmc2209 {

#define TMC2209_SUB_SENSORS(X) \
  X(actual_current, "Actual Current") \
  X(stallguard_result, "StallGuard Result") \
  X(motor_load, "Motor Load") \
  X(pwm_scale_sum, "PWM Scale Sum") \
  X(pwm_scale_auto, "PWM Scale Auto") \
  X(pwm_ofs_auto, "PWM Offset Auto") \
  X(pwm_grad_auto, "PWM Gradient Auto")

class TMC2209Sensor : public PollingComponent {
 public:
  explicit TMC2209Sensor(TMC2209Stepper *parent) : parent_(parent) {}

  void update() override;
  void dump_config() override;

  SUB_SENSORS(TMC2209_SUB_SENSORS)

 protected:
  TMC2209Stepper *parent_;
};

}  // namespace esphome::tmc2209
