#pragma once

#include "esphome/core/component.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/i2c/i2c.h"

namespace esphome::dht12 {

#define DHT12_SUB_SENSORS(SENSOR) \
  SENSOR(temperature, "Temperature") \
  SENSOR(humidity, "Humidity")

class DHT12Component final : public PollingComponent, public i2c::I2CDevice {
  SUB_SENSORS(DHT12_SUB_SENSORS)

 public:
  void setup() override;
  void dump_config() override;
  void update() override;

 protected:
  bool read_data_(uint8_t *data);
};

}  // namespace esphome::dht12
