#pragma once

#include "../pylontech.h"
#include "esphome/components/sensor/sensor.h"

namespace esphome::pylontech {

#define PYLONTECH_SUB_SENSORS(SENSOR) \
  SENSOR(voltage, "Voltage") \
  SENSOR(current, "Current") \
  SENSOR(temperature, "Temperature") \
  SENSOR(temperature_low, "Temperature low") \
  SENSOR(temperature_high, "Temperature high") \
  SENSOR(voltage_low, "Voltage low") \
  SENSOR(voltage_high, "Voltage high") \
  SENSOR(coulomb, "Coulomb") \
  SENSOR(mos_temperature, "MOS Temperature")

class PylontechSensor final : public PylontechListener {
 public:
  explicit PylontechSensor(uint8_t bat_num) : PylontechListener(bat_num) {}
  void dump_config() override;

  SUB_SENSORS(PYLONTECH_SUB_SENSORS)

  void on_line_read(LineContents *line) override;

#ifdef PYLONTECH_SENSOR_CELL_COUNT
  void add_cell(uint8_t cell, sensor::Sensor *voltage, sensor::Sensor *temperature) {
    this->cells_.push_back({voltage, temperature, cell});
  }
  void on_cells_read(const CellArray &cells, cell_mask_t read) override;

 protected:
  struct CellSensors {
    sensor::Sensor *voltage;
    sensor::Sensor *temperature;
    uint8_t cell;
  };
  StaticVector<CellSensors, PYLONTECH_SENSOR_CELL_COUNT> cells_;
#endif
};

}  // namespace esphome::pylontech
