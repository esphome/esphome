#pragma once

#include "esphome/components/i2c/i2c.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/core/component.h"
#include "esphome/core/preferences.h"

namespace esphome::grove_gas_mc_v2 {

#define GROVE_GAS_MC_V2_SUB_SENSORS(SENSOR) \
  SENSOR(tvoc, "TVOC") \
  SENSOR(carbon_monoxide, "Carbon Monoxide") \
  SENSOR(nitrogen_dioxide, "Nitrogen Dioxide") \
  SENSOR(ethanol, "Ethanol")

class GroveGasMultichannelV2Component final : public PollingComponent, public i2c::I2CDevice {
  SUB_SENSORS(GROVE_GAS_MC_V2_SUB_SENSORS)

 public:
  /// Setup the sensor and test for a connection.
  void setup() override;
  /// Schedule temperature+pressure readings.
  void update() override;

  void dump_config() override;

 protected:
  bool read_sensor_(uint8_t address, sensor::Sensor *sensor);
};

}  // namespace esphome::grove_gas_mc_v2
