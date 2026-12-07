#pragma once

#include "esphome/components/sensor/sensor.h"
#include "esphome/components/tmc2209/tmc2209.h"
#include "esphome/core/component.h"

namespace esphome::tmc2209 {

class TMC2209Sensor : public PollingComponent {
 public:
  explicit TMC2209Sensor(TMC2209Stepper *parent) : parent_(parent) {}

  void update() override;
  void dump_config() override;

  SUB_SENSORS((actual_current, "Actual Current"),        //
              (stallguard_result, "StallGuard Result"),  //
              (motor_load, "Motor Load"),                //
              (pwm_scale_sum, "PWM Scale Sum"),          //
              (pwm_scale_auto, "PWM Scale Auto"),        //
              (pwm_ofs_auto, "PWM Offset Auto"),         //
              (pwm_grad_auto, "PWM Gradient Auto"))

 protected:
  TMC2209Stepper *parent_;
};

}  // namespace esphome::tmc2209
