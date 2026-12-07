#pragma once

#include "esphome/core/component.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/i2c/i2c.h"

namespace esphome::mpu6050 {

class MPU6050Component final : public PollingComponent, public i2c::I2CDevice {
  SUB_SENSORS((accel_x, "Acceleration X"),   //
              (accel_y, "Acceleration Y"),   //
              (accel_z, "Acceleration Z"),   //
              (temperature, "Temperature"),  //
              (gyro_x, "Gyro X"),            //
              (gyro_y, "Gyro Y"),            //
              (gyro_z, "Gyro Z"))

 public:
  void setup() override;
  void dump_config() override;

  void update() override;

 protected:
  /// Configure the sensor; false on an I2C failure.
  bool setup_registers_();
};

}  // namespace esphome::mpu6050
