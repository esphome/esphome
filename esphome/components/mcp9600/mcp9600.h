#pragma once

#include "esphome/core/component.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/i2c/i2c.h"

namespace esphome::mcp9600 {

enum MCP9600ThermocoupleType : uint8_t {
  MCP9600_THERMOCOUPLE_TYPE_K = 0b000,
  MCP9600_THERMOCOUPLE_TYPE_J = 0b001,
  MCP9600_THERMOCOUPLE_TYPE_T = 0b010,
  MCP9600_THERMOCOUPLE_TYPE_N = 0b011,
  MCP9600_THERMOCOUPLE_TYPE_S = 0b100,
  MCP9600_THERMOCOUPLE_TYPE_E = 0b101,
  MCP9600_THERMOCOUPLE_TYPE_B = 0b110,
  MCP9600_THERMOCOUPLE_TYPE_R = 0b111,
};

#define MCP9600_SUB_SENSORS(SENSOR) \
  SENSOR(hot_junction, "Hot Junction Temperature") \
  SENSOR(cold_junction, "Cold Junction Temperature")

class MCP9600Component final : public PollingComponent, public i2c::I2CDevice {
  SUB_SENSORS(MCP9600_SUB_SENSORS)

 public:
  void setup() override;
  void dump_config() override;
  void update() override;

  void set_thermocouple_type(MCP9600ThermocoupleType thermocouple_type) {
    this->thermocouple_type_ = thermocouple_type;
  };

 protected:
  uint8_t device_id_{0};

  MCP9600ThermocoupleType thermocouple_type_{MCP9600_THERMOCOUPLE_TYPE_K};
};

}  // namespace esphome::mcp9600
