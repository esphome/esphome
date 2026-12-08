#pragma once

#include "esphome/core/component.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/modbus/modbus.h"

#include <span>

namespace esphome::pzemac {

#define PZEMAC_SUB_SENSORS(SENSOR) \
  SENSOR(voltage, "Voltage") \
  SENSOR(current, "Current") \
  SENSOR(power, "Power") \
  SENSOR(energy, "Energy") \
  SENSOR(frequency, "Frequency") \
  SENSOR(power_factor, "Power Factor")

class PZEMAC final : public PollingComponent, public modbus::ModbusClientDevice {
 public:
  SUB_SENSORS(PZEMAC_SUB_SENSORS)

  void update() override;

  void on_read_input_registers(uint16_t start_address, std::span<const uint16_t> registers,
                               modbus::ResponseStatus status) override;
  void on_custom_response(std::span<const uint8_t> request_pdu, std::span<const uint8_t> response_pdu,
                          modbus::ResponseStatus status) override;

  void dump_config() override;
  void reset_energy();
};

}  // namespace esphome::pzemac
