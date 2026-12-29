#include "aqi_sensor.h"
#include "esphome/core/log.h"

namespace esphome::aqi {

ESPHOME_LOG_TAG(TAG, "aqi");

static constexpr uint32_t CALCULATE_DEFER_ID = 0;

// Helper function to convert the internal calculation type enum into a human readable string
static const char *calculation_type_to_string(AQICalculatorType type) {
  switch (type) {
    case AQI_TYPE:
      return "AQI";
    case CAQI_TYPE:
      return "CAQI";
    case EAQI_TYPE:
      return "EAQI";
    default:
      return "UNKNOWN";
  }
}

void AQISensor::setup() {
  if (this->pm_2_5_sensor_ != nullptr) {
    this->pm_2_5_sensor_->add_on_state_callback([this](float value) {
      this->pm_2_5_value_ = value;
      this->defer("update", [this]() { this->calculate_aqi_(); });
    });
  }
  if (this->pm_10_0_sensor_ != nullptr) {
    this->pm_10_0_sensor_->add_on_state_callback([this](float value) {
      this->pm_10_0_value_ = value;
      // Defer calculation to avoid double-publishing if both sensors update in the same loop
      this->defer("update", [this]() { this->calculate_aqi_(); });
    });
  }
}

void AQISensor::dump_config() {
  ESP_LOGCONFIG(TAG, "AQI Sensor:");
  // Use the string conversion helper to display the active calculation standard
  ESP_LOGCONFIG(TAG, "  Calculation Type: %s", calculation_type_to_string(this->aqi_calc_type_));
  if (this->pm_2_5_sensor_ != nullptr) {
    ESP_LOGCONFIG(TAG, "  PM2.5 Sensor: '%s'",
                  LOG_STR_ARG(this->pm_2_5_sensor_->get_log_name()));
  }
  if (this->pm_10_0_sensor_ != nullptr) {
    ESP_LOGCONFIG(TAG, "  PM10 Sensor: '%s'",
                  LOG_STR_ARG(this->pm_10_0_sensor_->get_log_name()));
  }
  LOG_SENSOR("  ", "AQI", this);
}

void AQISensor::calculate_aqi_() {
  if (std::isnan(this->pm_2_5_value_) || std::isnan(this->pm_10_0_value_)) {
    return;
  }

  AbstractAQICalculator *calculator = this->aqi_calculator_factory_.get_calculator(this->aqi_calc_type_);
  if (calculator == nullptr) {
    ESP_LOGW(TAG, "Unknown AQI calculator type");
    return;
  }
  // Calculate the final AQI using the configured calculation standard and instantly publish the new state.
  this->publish_state(calculator->get_aqi(this->pm_2_5_value_, this->pm_10_0_value_));
}

}  // namespace esphome::aqi
