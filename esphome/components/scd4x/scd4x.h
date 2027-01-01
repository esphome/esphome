#pragma once
#include <vector>
#include "esphome/core/application.h"
#include "esphome/core/component.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/sensirion_common/i2c_sensirion.h"

namespace esphome::scd4x {

enum MeasurementMode : uint8_t {
  PERIODIC,
  LOW_POWER_PERIODIC,
  SINGLE_SHOT,
  SINGLE_SHOT_RHT_ONLY,
};

class SCD4XComponent final : public PollingComponent, public sensirion_common::SensirionI2CDevice {
  SUB_SENSORS((co2, "CO2"), (temperature, "Temperature"), (humidity, "Humidity"))
  // Input sensors for compensation
  SUB_SENSOR(ambient_pressure_source)

 public:
  void setup() override;
  void dump_config() override;
  void update() override;

  void set_automatic_self_calibration(bool asc) { enable_asc_ = asc; }
  void set_automatic_self_calibration_target(uint16_t target) { this->asc_target_ = target; }
  void set_altitude_compensation(uint16_t altitude) { altitude_compensation_ = altitude; }
  void set_ambient_pressure_compensation(float pressure_in_hpa);
  void set_temperature_offset(float offset) { temperature_offset_ = offset; };

  void set_measurement_mode(MeasurementMode mode) { measurement_mode_ = mode; }
#ifdef USE_SCD4X_READY_DIAGNOSTICS
  void set_ready_diagnostics(bool enabled) { this->ready_diagnostics_ = enabled; }
#endif
  bool perform_forced_calibration(uint16_t current_co2_concentration);
  bool factory_reset();

 protected:
  bool update_ambient_pressure_compensation_(uint16_t pressure_in_hpa);
  bool start_measurement_();
  void handle_poll_failure_();
  void poll_measurement_();
#ifdef USE_SCD4X_READY_DIAGNOSTICS
  static constexpr uint32_t DIAGNOSTIC_INTERVAL_ID = 0;
#endif

  float temperature_offset_;
  uint16_t altitude_compensation_{0};
  uint16_t ambient_pressure_{0};        // Per datasheet, valid values are 700 to 1200 hPa; 0 is a valid sentinel value
  uint32_t sample_period_start_ms_{0};  // Time of the last sample or measurement start.
  uint32_t restart_ms_{0};
#ifdef USE_SCD4X_READY_DIAGNOSTICS
  uint32_t diagnostic_start_ms_{0};
#endif
  uint16_t asc_target_{0};  // 0: keep the sensor's own target (400 ppm by default)
  uint8_t failed_polls_{0};
#ifdef USE_SCD4X_READY_DIAGNOSTICS
  uint8_t diagnostic_checks_{0};
#endif
  enum class Operation : uint8_t { IDLE, RECOVERING, RESETTING, CALIBRATING };
  Operation operation_ : 2 {Operation::IDLE};
  bool initialized_ : 1 {false};
  bool has_sample_ : 1 {false};
  bool awaiting_restart_sample_ : 1 {false};
  bool enable_asc_ : 1 {false};
#ifdef USE_SCD4X_READY_DIAGNOSTICS
  bool ready_diagnostics_ : 1 {false};
  bool diagnosing_ : 1 {false};
#endif
  MeasurementMode measurement_mode_{PERIODIC};
};

}  // namespace esphome::scd4x
