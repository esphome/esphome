#pragma once

#include "esphome/core/component.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/i2c/i2c.h"

namespace esphome::bmi160 {

class BMI160Component final : public PollingComponent, public i2c::I2CDevice {
 protected:
  // First so it packs into the padding after I2CDevice::address_
  bool setup_complete_{false};

  SUB_SENSORS((acceleration_x, "Acceleration X"),  //
              (acceleration_y, "Acceleration Y"),  //
              (acceleration_z, "Acceleration Z"),  //
              (temperature, "Temperature"),        //
              (gyroscope_x, "Gyro X"),             //
              (gyroscope_y, "Gyro Y"),             //
              (gyroscope_z, "Gyro Z"))

 public:
  void setup() override;
  void dump_config() override;

  void update() override;
};

}  // namespace esphome::bmi160
