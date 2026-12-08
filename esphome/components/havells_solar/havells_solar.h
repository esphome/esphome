#pragma once

#include "esphome/core/component.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/modbus/modbus.h"

#include <span>

namespace esphome::havells_solar {

#define HAVELLS_SOLAR_SUB_SENSORS(SENSOR) \
  SENSOR(frequency, "Frequency") \
  SENSOR(active_power, "Active Power") \
  SENSOR(reactive_power, "Reactive Power") \
  SENSOR(energy_production_day, "Today Generation") \
  SENSOR(total_energy_production, "Total Generation") \
  SENSOR(total_generation_time, "Total Generation Time") \
  SENSOR(today_generation_time, "Today Generation Time") \
  SENSOR(inverter_module_temp, "Inverter Module Temp") \
  SENSOR(inverter_inner_temp, "Inverter Inner Temp") \
  SENSOR(inverter_bus_voltage, "Inverter Bus Voltage") \
  SENSOR(insulation_of_pv_n_to_ground, "Insulation Of PV- To Ground") \
  SENSOR(gfci_value, "GFCI Value") \
  SENSOR(dci_of_r, "DCI Of R") \
  SENSOR(dci_of_s, "DCI Of S") \
  SENSOR(dci_of_t, "DCI Of T")

class HavellsSolar final : public PollingComponent, public modbus::ModbusClientDevice {
 public:
  void set_voltage_sensor(uint8_t phase, sensor::Sensor *voltage_sensor) {
    this->phases_[phase].setup = true;
    this->phases_[phase].voltage_sensor_ = voltage_sensor;
  }
  void set_current_sensor(uint8_t phase, sensor::Sensor *current_sensor) {
    this->phases_[phase].setup = true;
    this->phases_[phase].current_sensor_ = current_sensor;
  }
  void set_pv_voltage_sensor(uint8_t pv, sensor::Sensor *voltage_sensor) {
    this->pvs_[pv].setup = true;
    this->pvs_[pv].voltage_sensor_ = voltage_sensor;
  }
  void set_pv_current_sensor(uint8_t pv, sensor::Sensor *current_sensor) {
    this->pvs_[pv].setup = true;
    this->pvs_[pv].current_sensor_ = current_sensor;
  }
  void set_pv_active_power_sensor(uint8_t pv, sensor::Sensor *active_power_sensor) {
    this->pvs_[pv].setup = true;
    this->pvs_[pv].active_power_sensor_ = active_power_sensor;
  }
  void set_pv_voltage_sampled_by_secondary_cpu_sensor(uint8_t pv,
                                                      sensor::Sensor *voltage_sampled_by_secondary_cpu_sensor) {
    this->pvs_[pv].setup = true;
    this->pvs_[pv].voltage_sampled_by_secondary_cpu_sensor_ = voltage_sampled_by_secondary_cpu_sensor;
  }
  void set_pv_insulation_of_p_to_ground_sensor(uint8_t pv, sensor::Sensor *insulation_of_p_to_ground_sensor) {
    this->pvs_[pv].setup = true;
    this->pvs_[pv].insulation_of_p_to_ground_sensor_ = insulation_of_p_to_ground_sensor;
  }
  SUB_SENSORS(HAVELLS_SOLAR_SUB_SENSORS)

  void update() override;

  void on_read_holding_registers(uint16_t start_address, std::span<const uint16_t> registers,
                                 modbus::ResponseStatus status) override;

  void dump_config() override;

 protected:
  struct HAVELLSPhase {
    bool setup{false};
    sensor::Sensor *voltage_sensor_{nullptr};
    sensor::Sensor *current_sensor_{nullptr};
  } phases_[3];
  struct HAVELLSPV {
    bool setup{false};
    sensor::Sensor *voltage_sensor_{nullptr};
    sensor::Sensor *current_sensor_{nullptr};
    sensor::Sensor *active_power_sensor_{nullptr};
    sensor::Sensor *voltage_sampled_by_secondary_cpu_sensor_{nullptr};
    sensor::Sensor *insulation_of_p_to_ground_sensor_{nullptr};
  } pvs_[2];
};

}  // namespace esphome::havells_solar
