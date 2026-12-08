#pragma once

#include "esphome/core/component.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/modbus/modbus.h"

#include <span>

namespace esphome::kuntze {

#define KUNTZE_SUB_SENSORS(X) \
  X(ph, "pH") \
  X(temperature, "temperature") \
  X(dis1, "DIS1") \
  X(dis2, "DIS2") \
  X(redox, "REDOX") \
  X(ec, "EC") \
  X(oci, "OCI")

class Kuntze final : public PollingComponent, public modbus::ModbusClientDevice {
  SUB_SENSORS(KUNTZE_SUB_SENSORS)

 public:
  void update() override;

  void on_read_holding_registers(uint16_t start_address, std::span<const uint16_t> registers,
                                 modbus::ResponseStatus status) override;

  void dump_config() override;
};

}  // namespace esphome::kuntze
