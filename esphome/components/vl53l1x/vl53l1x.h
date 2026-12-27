#pragma once

#include "esphome/components/i2c/i2c.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/core/component.h"
#include "esphome/core/gpio.h"

namespace esphome::vl53l1x {

// Values index the distance mode and timing budget tables in the .cpp.
enum DistanceMode : uint8_t {
  DISTANCE_MODE_SHORT = 0,
  DISTANCE_MODE_MEDIUM = 1,
  DISTANCE_MODE_LONG = 2,
};

class VL53L1XSensor : public sensor::Sensor, public PollingComponent, public i2c::I2CDevice {
 public:
  VL53L1XSensor();

  void setup() override;
  void loop() override;
  void update() override;
  void dump_config() override;

  void set_enable_pin(GPIOPin *pin) { this->enable_pin_ = pin; }
  void set_distance_mode(DistanceMode mode) { this->distance_mode_ = mode; }
  void set_timing_budget(uint16_t budget_ms) { this->budget_ms_ = budget_ms; }
  // Rate in MCPS as the register's 9.7 fixed point value; codegen converts it.
  void set_signal_rate_limit(uint16_t limit) { this->signal_rate_limit_ = limit; }
  void set_offset(int16_t offset_mm) { this->offset_mm_ = offset_mm; }
  void set_roi(uint8_t width, uint8_t height) {
    this->roi_width_ = width;
    this->roi_height_ = height;
  }
  void set_roi_center(uint8_t center) { this->roi_center_ = center; }
  void set_max_timeouts(uint16_t n) { this->max_timeouts_ = n; }

 protected:
  void hold_in_reset_() {
    if (this->enable_pin_ != nullptr)
      this->enable_pin_->digital_write(false);
  }
  void fail_at_default_address_(const LogString *message);
  const LogString *bring_up_(uint8_t attempts, uint32_t timeout_ms);
  void measurement_failed_();
  void recover_();
  bool wait_for_boot_(uint8_t attempts, uint32_t timeout_ms);
  bool configure_();
  bool start_ranging_();

  bool write_word16_(uint16_t reg, uint16_t value);
  bool read_word16_(uint16_t reg, uint16_t *value);

  // Every instance, so the first setup() can hold all sensors with an enable pin in reset.
  static VL53L1XSensor *first_sensor;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

  VL53L1XSensor *next_{nullptr};
  GPIOPin *enable_pin_{nullptr};
  uint32_t measurement_start_{0};
  uint32_t recoveries_{0};
  uint16_t budget_ms_{50};                          // Must match the YAML default
  uint16_t signal_rate_limit_{128};                 // 1.0 MCPS; must match the YAML default
  int16_t offset_mm_{0};                            // Must match the YAML default
  uint16_t failed_measurements_{0};                 // In a row; the sensor is recovered at max_timeouts_
  uint16_t max_timeouts_{5};                        // Must match the YAML default
  uint8_t roi_width_{16};                           // Must match the YAML default
  uint8_t roi_height_{16};                          // Must match the YAML default
  uint8_t roi_center_{0};                           // 0 selects the centre the way the ULD does
  DistanceMode distance_mode_{DISTANCE_MODE_LONG};  // Must match the YAML default
  bool first_result_{true};
  bool configured_{true};  // False after a recovery that failed before the configuration was complete
};

}  // namespace esphome::vl53l1x
