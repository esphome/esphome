#pragma once

#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#ifdef USE_SENSOR
#include "esphome/components/sensor/sensor.h"
#endif  // USE_SENSOR
#ifdef USE_BINARY_SENSOR
#include "esphome/components/binary_sensor/binary_sensor.h"
#endif  // USE_BINARY_SENSOR
#ifdef USE_TEXT_SENSOR
#include "esphome/components/text_sensor/text_sensor.h"
#endif  // USE_TEXT_SENSOR
#include "esphome/components/i2c/i2c.h"

namespace esphome::gdk101 {

static const uint8_t GDK101_REG_READ_FIRMWARE = 0xB4;        // Firmware version
static const uint8_t GDK101_REG_RESET = 0xA0;                // Reset register - reading its value triggers reset
static const uint8_t GDK101_REG_READ_STATUS = 0xB0;          // Status register
static const uint8_t GDK101_REG_READ_MEASURING_TIME = 0xB1;  // Measuring time
static const uint8_t GDK101_REG_READ_10MIN_AVG = 0xB2;       // Average radiation dose per 10 min
static const uint8_t GDK101_REG_READ_1MIN_AVG = 0xB3;        // Average radiation dose per 1 min

class GDK101Component final : public PollingComponent, public i2c::I2CDevice {
#ifdef USE_SENSOR
  SUB_SENSORS((radiation_dose_per_1m, "Average Radaition Dose per 1 minute"),     //
              (radiation_dose_per_10m, "Average Radaition Dose per 10 minutes"),  //
              (status, "Status"),                                                 //
              (measurement_duration, "Measurement Duration"))
#endif  // USE_SENSOR
#ifdef USE_BINARY_SENSOR
  SUB_BINARY_SENSOR(vibration)
#endif  // USE_BINARY_SENSOR
#ifdef USE_TEXT_SENSOR
  SUB_TEXT_SENSOR(fw_version)
#endif  // USE_TEXT_SENSOR

 public:
  void setup() override;
  void dump_config() override;
  void update() override;

 protected:
  bool read_bytes_with_retry_(uint8_t a_register, uint8_t *data, uint8_t len);
  bool try_reset_();
  bool reset_sensor_(uint8_t *data);
  bool read_dose_1m_(uint8_t *data);
  bool read_dose_10m_(uint8_t *data);
  bool read_status_(uint8_t *data);
  bool read_fw_version_(uint8_t *data);
  bool read_measurement_duration_(uint8_t *data);
  bool reset_complete_{false};
  uint8_t reset_retries_remaining_{0};
};

}  // namespace esphome::gdk101
