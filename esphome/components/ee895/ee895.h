#pragma once

#include "esphome/core/component.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/i2c/i2c.h"

namespace esphome::ee895 {

#define EE895_SUB_SENSORS(SENSOR) \
  SENSOR(co2, "CO2") \
  SENSOR(temperature, "Temperature") \
  SENSOR(pressure, "Pressure")

/// This class implements support for the ee895 of temperature i2c sensors.
class EE895Component final : public PollingComponent, public i2c::I2CDevice {
  SUB_SENSORS(EE895_SUB_SENSORS)

 public:
  void setup() override;
  void dump_config() override;
  void update() override;

 protected:
  void write_command_(uint16_t addr, uint16_t reg_cnt);
  float read_float_();
  uint16_t calc_crc16_(const uint8_t buf[], uint8_t len);
};

}  // namespace esphome::ee895
