#pragma once

#include "esphome/core/component.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/modbus/modbus.h"

#include <span>

namespace esphome::kuntze {

#define KUNTZE_SUB_SENSORS(SENSOR) \
  SENSOR(ph, "pH") \
  SENSOR(temperature, "temperature") \
  SENSOR(dis1, "DIS1") \
  SENSOR(dis2, "DIS2") \
  SENSOR(redox, "REDOX") \
  SENSOR(ec, "EC") \
  SENSOR(oci, "OCI")

class Kuntze final : public PollingComponent, public modbus::ModbusClientDevice {
  SUB_SENSORS(KUNTZE_SUB_SENSORS)

 public:
  void update() override;

  void on_read_holding_registers(uint16_t start_address, std::span<const uint16_t> registers,
                                 modbus::ResponseStatus status) override;

  void dump_config() override;
};

}  // namespace esphome::kuntze
