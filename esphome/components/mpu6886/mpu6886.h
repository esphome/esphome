#pragma once

#include "esphome/core/component.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/i2c/i2c.h"

namespace esphome::mpu6886 {

#define MPU6886_SUB_SENSORS(X) \
  X(accel_x, "Acceleration X") \
  X(accel_y, "Acceleration Y") \
  X(accel_z, "Acceleration Z") \
  X(temperature, "Temperature") \
  X(gyro_x, "Gyro X") \
  X(gyro_y, "Gyro Y") \
  X(gyro_z, "Gyro Z")

class MPU6886Component final : public PollingComponent, public i2c::I2CDevice {
  SUB_SENSORS(MPU6886_SUB_SENSORS)

 public:
  void setup() override;
  void dump_config() override;

  void update() override;

 protected:
  /// Configure the sensor; false on an I2C failure.
  bool setup_registers_();
};

}  // namespace esphome::mpu6886
