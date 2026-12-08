#pragma once

#include "esphome/core/component.h"
#include "esphome/components/sensor/sensor.h"

namespace esphome::ens160_base {

#define ENS160_BASE_SUB_SENSORS(SENSOR) \
  SENSOR(eco2, "CO2 Sensor:") \
  SENSOR(tvoc, "TVOC Sensor:") \
  SENSOR(aqi, "AQI Sensor:")

class ENS160Component : public PollingComponent, public sensor::Sensor {
  SUB_SENSORS(ENS160_BASE_SUB_SENSORS)
  // Input sensors for humidity and temperature compensation
  SUB_SENSOR(humidity)
  SUB_SENSOR(temperature)

 public:
  void setup() override;
  void update() override;
  void dump_config() override;

 protected:
  void send_env_data_();

  enum ValidityFlag {
    NORMAL_OPERATION = 0,
    WARMING_UP,
    INITIAL_STARTUP,
    INVALID_OUTPUT,
  } validity_flag_;

  bool warming_up_{false};
  bool initial_startup_{false};

  virtual bool read_byte(uint8_t a_register, uint8_t *data) = 0;
  virtual bool write_byte(uint8_t a_register, uint8_t data) = 0;
  virtual bool read_bytes(uint8_t a_register, uint8_t *data, size_t len) = 0;
  virtual bool write_bytes(uint8_t a_register, uint8_t *data, size_t len) = 0;

  uint8_t firmware_ver_major_{0};
  uint8_t firmware_ver_minor_{0};
  uint8_t firmware_ver_build_{0};
};

}  // namespace esphome::ens160_base
