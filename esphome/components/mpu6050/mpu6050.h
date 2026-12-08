#pragma once

#include "esphome/core/component.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/i2c/i2c.h"

namespace esphome::mpu6050 {

#define MPU6050_SUB_SENSORS(SENSOR) \
  SENSOR(accel_x, "Acceleration X") \
  SENSOR(accel_y, "Acceleration Y") \
  SENSOR(accel_z, "Acceleration Z") \
  SENSOR(temperature, "Temperature") \
  SENSOR(gyro_x, "Gyro X") \
  SENSOR(gyro_y, "Gyro Y") \
  SENSOR(gyro_z, "Gyro Z")

class MPU6050Component final : public PollingComponent, public i2c::I2CDevice {
  SUB_SENSORS(MPU6050_SUB_SENSORS)

 public:
  void setup() override;
  void dump_config() override;

  void update() override;

 protected:
  /// Configure the sensor; false on an I2C failure.
  bool setup_registers_();
};

}  // namespace esphome::mpu6050
