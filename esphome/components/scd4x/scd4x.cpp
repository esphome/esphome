#include "scd4x.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome::scd4x {

ESPHOME_LOG_TAG(TAG, "scd4x");

static constexpr uint16_t SCD4X_CMD_GET_SERIAL_NUMBER = 0x3682;
static constexpr uint16_t SCD4X_CMD_TEMPERATURE_OFFSET = 0x241d;
static constexpr uint16_t SCD4X_CMD_ALTITUDE_COMPENSATION = 0x2427;
static constexpr uint16_t SCD4X_CMD_AMBIENT_PRESSURE_COMPENSATION = 0xe000;
static constexpr uint16_t SCD4X_CMD_AUTOMATIC_SELF_CALIBRATION = 0x2416;
static constexpr uint16_t SCD4X_CMD_AUTOMATIC_SELF_CALIBRATION_TARGET = 0x243a;
static constexpr uint16_t SCD4X_CMD_START_CONTINUOUS_MEASUREMENTS = 0x21b1;
static constexpr uint16_t SCD4X_CMD_START_LOW_POWER_CONTINUOUS_MEASUREMENTS = 0x21ac;
static constexpr uint16_t SCD4X_CMD_START_LOW_POWER_SINGLE_SHOT = 0x219d;  // SCD41 and SCD43 only
static constexpr uint16_t SCD4X_CMD_START_LOW_POWER_SINGLE_SHOT_RHT_ONLY = 0x2196;
static constexpr uint16_t SCD4X_CMD_GET_DATA_READY_STATUS = 0xe4b8;
static constexpr uint16_t SCD4X_CMD_READ_MEASUREMENT = 0xec05;
static constexpr uint16_t SCD4X_CMD_PERFORM_FORCED_CALIBRATION = 0x362f;
static constexpr uint16_t SCD4X_CMD_STOP_MEASUREMENTS = 0x3f86;
static constexpr uint16_t SCD4X_CMD_FACTORY_RESET = 0x3632;
static constexpr uint16_t SCD4X_CMD_GET_SENSOR_VARIANT = 0x202f;
static constexpr float SCD4X_TEMPERATURE_OFFSET_MULTIPLIER = (1 << 16) / 175.0f;

void SCD4XComponent::setup() {
  // the sensor needs 1000 ms to enter the idle state
  this->set_timeout(1000, [this]() {
    this->status_clear_error();
    if (!this->setup_check(this->write_command(SCD4X_CMD_STOP_MEASUREMENTS), LOG_STR("Failed to stop measurements")))
      return;
    // According to the SCD4x datasheet the sensor will only respond to other commands after waiting 500 ms after
    // issuing the stop_periodic_measurement command
    this->set_timeout(500, [this]() {
      uint16_t raw_serial_number[3];
      if (!this->setup_check(this->get_register(SCD4X_CMD_GET_SERIAL_NUMBER, raw_serial_number, 3, 1),
                             LOG_STR("Unable to read serial number")))
        return;
      ESP_LOGD(TAG, "Serial number %02x%02x%02x%02x%02x%02x", raw_serial_number[0] >> 8, raw_serial_number[0] & 0xFF,
               raw_serial_number[1] >> 8, raw_serial_number[1] & 0xFF, raw_serial_number[2] >> 8,
               raw_serial_number[2] & 0xFF);

      uint16_t sensor_variant;
      if (!this->setup_check(this->get_register(SCD4X_CMD_GET_SENSOR_VARIANT, &sensor_variant, 1, 1),
                             LOG_STR("Unable to identify sensor variant")))
        return;

      // The upper four bits identify the variant. The lower bits can vary.
      const uint16_t variant = sensor_variant >> 12;
      switch (variant) {
        case 0:
          ESP_LOGD(TAG, "Sensor variant: SCD40");
          if (this->measurement_mode_ == SINGLE_SHOT || this->measurement_mode_ == SINGLE_SHOT_RHT_ONLY) {
            this->mark_failed(LOG_STR("SCD40 does not support single-shot measurements"));
            return;
          }
          break;
        case 1:
          ESP_LOGD(TAG, "Sensor variant: SCD41");
          break;
        case 5:
          ESP_LOGD(TAG, "Sensor variant: SCD43");
          break;
        default:
          ESP_LOGE(TAG, "Unknown sensor variant: 0x%04X", sensor_variant);
          this->mark_failed(LOG_STR("Unknown sensor variant"));
          return;
      }

      if (!this->write_command(SCD4X_CMD_TEMPERATURE_OFFSET,
                               (uint16_t) (temperature_offset_ * SCD4X_TEMPERATURE_OFFSET_MULTIPLIER))) {
        this->mark_failed(LOG_STR("Error setting temperature offset"));
        return;
      }

      // The sensor needs 1 ms to process each settings command.
      delay(1);  // NOLINT

      // If pressure compensation available use it, else use altitude
      if (this->ambient_pressure_) {
        if (!this->setup_check(this->update_ambient_pressure_compensation_(this->ambient_pressure_),
                               LOG_STR("Error setting ambient pressure compensation")))
          return;
      } else {
        if (!this->setup_check(this->write_command(SCD4X_CMD_ALTITUDE_COMPENSATION, this->altitude_compensation_),
                               LOG_STR("Error setting altitude compensation")))
          return;
      }

      delay(1);  // NOLINT
      if (!this->setup_check(this->write_command(SCD4X_CMD_AUTOMATIC_SELF_CALIBRATION, this->enable_asc_ ? 1 : 0),
                             LOG_STR("Error setting automatic self calibration")))
        return;

      delay(1);  // NOLINT
      // Not every sensor firmware knows this command, so a failure only warns and keeps the default of 400 ppm.
      if (this->asc_target_ != 0) {
        if (!this->write_command(SCD4X_CMD_AUTOMATIC_SELF_CALIBRATION_TARGET, this->asc_target_)) {
          ESP_LOGW(TAG, "Error setting automatic self calibration target");
          this->asc_target_ = 0;  // dump_config shows only a target the sensor took
        }
        delay(1);  // NOLINT
      }

      this->initialized_ = true;
      // Finally start sensor measurements
      this->start_measurement_();
    });
  });
}

void SCD4XComponent::dump_config() {
  static const char *const MM_PERIODIC_STR = "Periodic (5s)";
  static const char *const MM_LOW_POWER_PERIODIC_STR = "Low power periodic (30s)";
  static const char *const MM_SINGLE_SHOT_STR = "Single shot";
  static const char *const MM_SINGLE_SHOT_RHT_ONLY_STR = "Single shot rht only";
  const char *measurement_mode_str = MM_PERIODIC_STR;

  switch (this->measurement_mode_) {
    case PERIODIC:
      // measurement_mode_str = MM_PERIODIC_STR;
      break;
    case LOW_POWER_PERIODIC:
      measurement_mode_str = MM_LOW_POWER_PERIODIC_STR;
      break;
    case SINGLE_SHOT:
      measurement_mode_str = MM_SINGLE_SHOT_STR;
      break;
    case SINGLE_SHOT_RHT_ONLY:
      measurement_mode_str = MM_SINGLE_SHOT_RHT_ONLY_STR;
      break;
  }

  ESP_LOGCONFIG(TAG, "SCD4X:");
  LOG_I2C_DEVICE(this);
  ESP_LOGCONFIG(TAG,
                "  Automatic self calibration: %s\n"
                "  Measurement mode: %s\n"
                "  Temperature offset: %.2f °C",
                ONOFF(this->enable_asc_), measurement_mode_str, this->temperature_offset_);
  if (this->asc_target_ != 0) {
    ESP_LOGCONFIG(TAG, "  Automatic self calibration target: %u ppm", this->asc_target_);
  }
  if (this->ambient_pressure_source_sensor_ != nullptr) {
    ESP_LOGCONFIG(TAG, "  Dynamic ambient pressure compensation using '%s'",
                  LOG_STR_ARG(this->ambient_pressure_source_sensor_->get_log_name()));
  } else {
    if (this->ambient_pressure_) {
      ESP_LOGCONFIG(TAG,
                    "  Altitude compensation disabled\n"
                    "  Ambient pressure compensation: %dmBar",
                    this->ambient_pressure_);
    } else {
      ESP_LOGCONFIG(TAG,
                    "  Ambient pressure compensation disabled\n"
                    "  Altitude compensation: %dm",
                    this->altitude_compensation_);
    }
  }
  LOG_UPDATE_INTERVAL(this);
  LOG_SUB_SENSORS(this);
}

void SCD4XComponent::update() {
  if (!this->initialized_ || this->operation_ != Operation::IDLE)
    return;
#ifdef USE_SCD4X_READY_DIAGNOSTICS
  if (this->diagnosing_)
    return;
#endif

  if (this->ambient_pressure_source_sensor_ != nullptr) {
    float pressure = this->ambient_pressure_source_sensor_->state;
    if (!std::isnan(pressure)) {
      this->set_ambient_pressure_compensation(pressure);
    }
  }

  uint32_t wait_time = 0;
  if (this->measurement_mode_ == SINGLE_SHOT || this->measurement_mode_ == SINGLE_SHOT_RHT_ONLY) {
    this->start_measurement_();
    wait_time =
        this->measurement_mode_ == SINGLE_SHOT ? 5000 : 50;  // Single shot measurement takes 5 secs rht mode 50 ms
  }
  this->set_timeout(wait_time, [this]() { this->poll_measurement_(); });
}

void SCD4XComponent::poll_measurement_() {
  if (this->operation_ != Operation::IDLE)
    return;
  if (!this->write_command(SCD4X_CMD_GET_DATA_READY_STATUS)) {
    ESP_LOGW(TAG, "Data ready status command failed");
    this->handle_poll_failure_();
    return;
  }

  delay(1);  // NOLINT
  uint16_t raw_read_status;
  if (!this->read_data(raw_read_status)) {
    ESP_LOGW(TAG, "Data ready status read failed (I2C or CRC)");
    this->handle_poll_failure_();
    return;
  }
  if ((raw_read_status & 0x07ff) == 0) {
    const bool periodic = this->measurement_mode_ == PERIODIC || this->measurement_mode_ == LOW_POWER_PERIODIC;
    const uint32_t interval = this->measurement_mode_ == LOW_POWER_PERIODIC ? 30000 : 5000;
    if (periodic && millis() - this->sample_period_start_ms_ < interval) {
      return;
    }
#ifdef USE_SCD4X_READY_DIAGNOSTICS
    if (!this->diagnosing_) {
#endif
      if (this->has_sample_) {
        ESP_LOGW(TAG, "Data not ready: status=0x%04X, last sample %u ms ago", raw_read_status,
                 (unsigned) (millis() - this->sample_period_start_ms_));
      } else {
        ESP_LOGW(TAG, "Data not ready: status=0x%04X, no valid sample yet", raw_read_status);
      }
#ifdef USE_SCD4X_READY_DIAGNOSTICS
    }
    if (this->ready_diagnostics_ && periodic) {
      if (!this->diagnosing_) {
        this->diagnostic_start_ms_ = millis();
        this->diagnostic_checks_ = 0;
        this->diagnosing_ = true;
        this->set_interval(DIAGNOSTIC_INTERVAL_ID, 1000, [this]() {
          // The scheduler can run the first interval callback before one second.
          const uint32_t elapsed = millis() - this->diagnostic_start_ms_;
          if (elapsed < (this->diagnostic_checks_ + 1U) * 1000U)
            return;
          this->diagnostic_checks_++;
          this->poll_measurement_();
        });
        return;
      }
      if (this->diagnostic_checks_ < 10)
        return;
    }
#endif
    this->handle_poll_failure_();
    return;
  }

  if (!this->write_command(SCD4X_CMD_READ_MEASUREMENT)) {
    ESP_LOGW(TAG, "Measurement command failed");
    this->handle_poll_failure_();
    return;
  }
  delay(1);  // NOLINT
  uint16_t raw_data[3];
  if (!this->read_data(raw_data, 3)) {
    ESP_LOGW(TAG, "Measurement read failed (I2C or CRC)");
    this->handle_poll_failure_();
    return;
  }
#ifdef USE_SCD4X_READY_DIAGNOSTICS
  if (this->diagnosing_) {
    this->cancel_interval(DIAGNOSTIC_INTERVAL_ID);
    this->diagnosing_ = false;
    ESP_LOGI(TAG, "Data ready after %u ms of diagnostics", (unsigned) (millis() - this->diagnostic_start_ms_));
  }
#endif
  if (this->awaiting_restart_sample_) {
    ESP_LOGI(TAG, "First valid sample after restart: %u ms", (unsigned) (millis() - this->restart_ms_));
    this->awaiting_restart_sample_ = false;
  }
  this->sample_period_start_ms_ = millis();
  this->has_sample_ = true;
  this->failed_polls_ = 0;
  this->status_clear_warning();
  PUBLISH_STATE(this->co2_sensor_, raw_data[0]);

  if (this->temperature_sensor_ != nullptr) {
    const float temperature = -45.0f + (175.0f * raw_data[1]) / (1 << 16);
    this->temperature_sensor_->publish_state(temperature);
  }
  if (this->humidity_sensor_ != nullptr) {
    const float humidity = (100.0f * raw_data[2]) / (1 << 16);
    this->humidity_sensor_->publish_state(humidity);
  }
}

void SCD4XComponent::handle_poll_failure_() {
#ifdef USE_SCD4X_READY_DIAGNOSTICS
  if (this->diagnosing_) {
    this->cancel_interval(DIAGNOSTIC_INTERVAL_ID);
    this->diagnosing_ = false;
  }
#endif
  this->status_set_warning();
  if (this->measurement_mode_ != PERIODIC && this->measurement_mode_ != LOW_POWER_PERIODIC)
    return;

  if (this->failed_polls_ < 3)
    this->failed_polls_++;
  if (this->failed_polls_ < 3)
    return;

  ESP_LOGW(TAG, "Restarting periodic measurements after three failed polls");
  if (!this->write_command(SCD4X_CMD_STOP_MEASUREMENTS)) {
    ESP_LOGW(TAG, "Measurement stop command failed");
    return;
  }
  this->operation_ = Operation::RECOVERING;
  // The sensor requires 500 ms after the stop command.
  this->set_timeout(500, [this]() {
    const bool started = this->start_measurement_();
    if (started) {
      ESP_LOGI(TAG, "Restart start command succeeded");
    } else {
      ESP_LOGI(TAG, "Restart start command failed");
    }
    if (!started) {
      this->operation_ = Operation::IDLE;
      this->status_set_warning();
      return;
    }
    this->restart_ms_ = millis();
    this->awaiting_restart_sample_ = true;
    this->status_set_warning();
    const uint32_t interval = this->measurement_mode_ == LOW_POWER_PERIODIC ? 30000 : 5000;
    this->set_timeout(interval, [this]() {
      this->failed_polls_ = 0;
      this->operation_ = Operation::IDLE;
    });
  });
}

bool SCD4XComponent::perform_forced_calibration(uint16_t current_co2_concentration) {
  /*
    Operate the SCD4x in the operation mode later used in normal sensor operation (periodic measurement, low power
    periodic measurement or single shot) for > 3 minutes in an environment with homogeneous and constant CO2
    concentration before performing a forced recalibration.
  */
  if (this->operation_ != Operation::IDLE)
    return false;
  if (!this->write_command(SCD4X_CMD_STOP_MEASUREMENTS)) {
    ESP_LOGE(TAG, "Failed to stop measurements");
    this->status_set_warning();
    return false;
  }
  this->operation_ = Operation::CALIBRATING;
#ifdef USE_SCD4X_READY_DIAGNOSTICS
  if (this->diagnosing_) {
    this->cancel_interval(DIAGNOSTIC_INTERVAL_ID);
    this->diagnosing_ = false;
  }
#endif
  this->set_timeout(500, [this, current_co2_concentration]() {
    bool calibrated = false;
    if (this->write_command(SCD4X_CMD_PERFORM_FORCED_CALIBRATION, current_co2_concentration)) {
      ESP_LOGD(TAG, "Setting forced calibration Co2 level %d ppm", current_co2_concentration);
      // The sensor returns the calibration result after 400 ms.
      delay(400);  // NOLINT
      uint16_t result;
      if (!this->read_data(result)) {
        ESP_LOGE(TAG, "Failed to read forced calibration result");
      } else if (result == 0xFFFF) {
        ESP_LOGE(TAG, "Forced calibration failed");
      } else {
        calibrated = true;
        ESP_LOGD(TAG, "Forced calibration complete, correction: %d ppm", static_cast<int>(result) - 0x8000);
      }
    } else {
      ESP_LOGE(TAG, "Failed to send forced calibration command");
    }
    const bool restarted = this->start_measurement_();
    if (restarted) {
      ESP_LOGI(TAG, "Measurement restart after forced calibration succeeded");
    } else {
      ESP_LOGI(TAG, "Measurement restart after forced calibration failed");
    }
    if (!calibrated || !restarted)
      this->status_set_warning();
    this->operation_ = Operation::IDLE;
  });
  return true;
}

bool SCD4XComponent::factory_reset() {
  if (!this->initialized_ || this->operation_ != Operation::IDLE)
    return false;
  if (!this->write_command(SCD4X_CMD_STOP_MEASUREMENTS)) {
    ESP_LOGE(TAG, "Failed to stop measurements");
    this->status_set_warning();
    return false;
  }

  this->operation_ = Operation::RESETTING;
#ifdef USE_SCD4X_READY_DIAGNOSTICS
  if (this->diagnosing_) {
    this->cancel_interval(DIAGNOSTIC_INTERVAL_ID);
    this->diagnosing_ = false;
  }
#endif
  this->set_timeout(500, [this]() {
    if (!this->write_command(SCD4X_CMD_FACTORY_RESET)) {
      ESP_LOGE(TAG, "Failed to send factory reset command");
      this->status_set_warning();
      this->operation_ = Operation::IDLE;
      return;
    }
    // The sensor does not accept commands for 1200 ms after a factory reset.
    this->set_timeout(1200, [this]() {
      if (!this->start_measurement_()) {
        ESP_LOGE(TAG, "Failed to restart measurements after factory reset");
      }
      this->operation_ = Operation::IDLE;
    });
  });
  return true;
}

void SCD4XComponent::set_ambient_pressure_compensation(float pressure_in_hpa) {
  if (this->operation_ == Operation::RESETTING)
    return;
  uint16_t new_ambient_pressure = static_cast<uint16_t>(pressure_in_hpa);
  if (!this->initialized_) {
    this->ambient_pressure_ = new_ambient_pressure;
    return;
  }
  // Only send pressure value if it has changed since last update
  if (new_ambient_pressure != this->ambient_pressure_) {
    this->update_ambient_pressure_compensation_(new_ambient_pressure);
    this->ambient_pressure_ = new_ambient_pressure;
  } else {
    ESP_LOGV(TAG, "Ambient pressure compensation skipped; no change required");
  }
}

bool SCD4XComponent::update_ambient_pressure_compensation_(uint16_t pressure_in_hpa) {
  if (this->write_command(SCD4X_CMD_AMBIENT_PRESSURE_COMPENSATION, pressure_in_hpa)) {
    ESP_LOGD(TAG, "Setting ambient pressure compensation to %d hPa", pressure_in_hpa);
    return true;
  } else {
    ESP_LOGE(TAG, "Error setting ambient pressure compensation");
    return false;
  }
}

bool SCD4XComponent::start_measurement_() {
  uint16_t measurement_command = SCD4X_CMD_START_CONTINUOUS_MEASUREMENTS;
  switch (this->measurement_mode_) {
    case PERIODIC:
      measurement_command = SCD4X_CMD_START_CONTINUOUS_MEASUREMENTS;
      break;
    case LOW_POWER_PERIODIC:
      measurement_command = SCD4X_CMD_START_LOW_POWER_CONTINUOUS_MEASUREMENTS;
      break;
    case SINGLE_SHOT:
      measurement_command = SCD4X_CMD_START_LOW_POWER_SINGLE_SHOT;
      break;
    case SINGLE_SHOT_RHT_ONLY:
      measurement_command = SCD4X_CMD_START_LOW_POWER_SINGLE_SHOT_RHT_ONLY;
      break;
  }

  uint8_t remaining_retries = 3;
  while (remaining_retries) {
    if (!this->write_command(measurement_command)) {
      ESP_LOGE(TAG, "Error starting measurements");
      this->status_set_warning();
      if (--remaining_retries == 0)
        return false;
      delay(50);  // NOLINT wait 50 ms and try again
      continue;
    }
    this->sample_period_start_ms_ = millis();
    this->has_sample_ = false;
    this->status_clear_warning();
    return true;
  }
  return false;
}

}  // namespace esphome::scd4x
