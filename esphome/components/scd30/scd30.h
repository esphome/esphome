#pragma once

#include "esphome/core/component.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/sensirion_common/i2c_sensirion.h"

namespace esphome::scd30 {

#define SCD30_SUB_SENSORS(SENSOR) \
  SENSOR(co2, "CO2") \
  SENSOR(humidity, "Humidity") \
  SENSOR(temperature, "Temperature")

/// This class implements support for the Sensirion scd30 i2c GAS (VOC and CO2eq) sensors.
class SCD30Component final : public Component, public sensirion_common::SensirionI2CDevice {
  SUB_SENSORS(SCD30_SUB_SENSORS)

 public:
  void set_automatic_self_calibration(bool asc) { enable_asc_ = asc; }
  void set_altitude_compensation(uint16_t altitude) { altitude_compensation_ = altitude; }
  void set_ambient_pressure_compensation(float pressure) {
    ambient_pressure_compensation_ = (uint16_t) (pressure * 1000);
  }
  void set_temperature_offset(float offset) { temperature_offset_ = offset; }
  void set_update_interval(uint16_t interval) { update_interval_ = interval; }
  bool force_recalibration_with_reference(uint16_t co2_reference);
  uint16_t get_forced_calibration_reference();

  void setup() override;
  void update();
  void dump_config() override;

 protected:
  bool is_data_ready_();

  bool enable_asc_{true};
  uint16_t altitude_compensation_{0xFFFF};
  uint16_t ambient_pressure_compensation_{0x0000};
  float temperature_offset_{0.0};
  uint16_t update_interval_{0xFFFF};
};

}  // namespace esphome::scd30
