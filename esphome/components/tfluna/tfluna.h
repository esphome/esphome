#pragma once

#include "esphome/core/defines.h"
#include "esphome/core/component.h"
#ifdef USE_SENSOR
#include "esphome/components/sensor/sensor.h"
#endif
#ifdef USE_TEXT_SENSOR
#include "esphome/components/text_sensor/text_sensor.h"
#endif
#ifdef USE_BUTTON
#include "esphome/components/button/button.h"
#endif
#include "esphome/components/i2c/i2c.h"

namespace esphome::tfluna {

#define TFLUNA_SUB_SENSORS(SENSOR) \
  SENSOR(distance, "Distance:") \
  SENSOR(temperature, "Temperature:") \
  SENSOR(signal_strength, "Signal Strength:") \
  SENSOR(timestamp, "Timestamp:")

class TFLuna : public i2c::I2CDevice, public PollingComponent {
#ifdef USE_SENSOR
  SUB_SENSORS(TFLUNA_SUB_SENSORS)
#endif
#ifdef USE_TEXT_SENSOR
  SUB_TEXT_SENSOR(version)
#endif
#ifdef USE_BUTTON
  SUB_BUTTON(factory_reset)
  SUB_BUTTON(restart)
#endif
 public:
  void setup() override;

  float get_setup_priority() const override { return setup_priority::LATE; }

  void dump_config() override;

  void update() override;

  void factory_reset();

  void restart();

 protected:
  char version_[12] = "unknown";

  uint16_t previous_timestamp_ = 0;

  [[nodiscard]] bool read_data_();

  void read_data_timeout_();

  [[nodiscard]] bool configure_();

  void reconfigure_();

  uint8_t attempt_ = 0;

  bool reconfigure_pending_ = false;
};

}  // namespace esphome::tfluna
