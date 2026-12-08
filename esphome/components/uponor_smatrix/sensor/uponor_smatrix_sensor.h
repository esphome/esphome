#pragma once

#include "esphome/components/sensor/sensor.h"
#include "esphome/components/uponor_smatrix/uponor_smatrix.h"

namespace esphome::uponor_smatrix {

#define UPONOR_SMATRIX_SUB_SENSORS(SENSOR) \
  SENSOR(temperature, "Temperature") \
  SENSOR(external_temperature, "External Temperature") \
  SENSOR(humidity, "Humidity") \
  SENSOR(target_temperature, "Target Temperature")

class UponorSmatrixSensor final : public sensor::Sensor, public UponorSmatrixDevice {
  SUB_SENSORS(UPONOR_SMATRIX_SUB_SENSORS)

 public:
  void dump_child_config() override;

 protected:
  void on_device_data(const UponorSmatrixData *data, size_t data_len) override;
};

}  // namespace esphome::uponor_smatrix
