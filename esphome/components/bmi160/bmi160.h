#pragma once

#include "esphome/core/component.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/i2c/i2c.h"

namespace esphome::bmi160 {

#define BMI160_SUB_SENSORS(SENSOR) \
  SENSOR(acceleration_x, "Acceleration X") \
  SENSOR(acceleration_y, "Acceleration Y") \
  SENSOR(acceleration_z, "Acceleration Z") \
  SENSOR(temperature, "Temperature") \
  SENSOR(gyroscope_x, "Gyro X") \
  SENSOR(gyroscope_y, "Gyro Y") \
  SENSOR(gyroscope_z, "Gyro Z")

class BMI160Component final : public PollingComponent, public i2c::I2CDevice {
 protected:
  // First so it packs into the padding after I2CDevice::address_
  bool setup_complete_{false};

  SUB_SENSORS(BMI160_SUB_SENSORS)

 public:
  void setup() override;
  void dump_config() override;

  void update() override;
};

}  // namespace esphome::bmi160
