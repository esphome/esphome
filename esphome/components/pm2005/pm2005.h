#pragma once

#include "esphome/core/component.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/i2c/i2c.h"

namespace esphome::pm2005 {

enum SensorType {
  PM2005,
  PM2105,
};

#define PM2005_SUB_SENSORS(SENSOR) \
  SENSOR(pm_1_0, "PM1.0") \
  SENSOR(pm_2_5, "PM2.5") \
  SENSOR(pm_10_0, "PM10 ")

class PM2005Component final : public PollingComponent, public i2c::I2CDevice {
 public:
  void set_sensor_type(SensorType sensor_type) { this->sensor_type_ = sensor_type; }

  void setup() override;
  void dump_config() override;
  void update() override;

 protected:
  uint8_t sensor_situation_{0};
  uint8_t data_buffer_[12];
  SensorType sensor_type_{PM2005};

  SUB_SENSORS(PM2005_SUB_SENSORS)
 protected:
  uint8_t situation_value_index_{3};
  uint8_t pm_1_0_value_index_{4};
  uint8_t pm_2_5_value_index_{6};
  uint8_t pm_10_0_value_index_{8};
  uint8_t measuring_value_index_{10};
};

}  // namespace esphome::pm2005
