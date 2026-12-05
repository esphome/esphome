#include "integration_sensor.h"

#include <cmath>

#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome::integration {

ESPHOME_LOG_TAG(TAG, "integration");

void IntegrationSensor::setup() {
#ifdef USE_INTEGRATION_PREFERENCES
  if (this->restore_) {
    this->pref_ = this->make_entity_preference<float>();
    float preference_value = 0;
    this->pref_.load(&preference_value);
    this->result_ = preference_value;
  }
#endif

  this->last_update_ = millis();

  this->publish_and_save_(this->result_);
  this->source_sensor_->add_on_state_callback([this](float state) { this->process_sensor_value_(state); });
}
void IntegrationSensor::dump_config() { LOG_SENSOR("", "Integration Sensor", this); }
void IntegrationSensor::process_sensor_value_(float value) {
  // No valid reading: drop the time base, so a gap in the source adds nothing.
  if (std::isnan(value)) {
    this->last_value_ = NAN;
    return;
  }
  const uint32_t now = millis();
  // First valid reading after a gap: only restart the time base.
  if (std::isnan(this->last_value_)) {
    this->last_value_ = value;
    this->last_update_ = now;
    return;
  }
  const double old_value = this->last_value_;
  const double new_value = value;
  const uint32_t dt_ms = now - this->last_update_;
  const double dt = dt_ms * this->get_time_factor_();
  double area = 0.0f;
  switch (this->method_) {
    case INTEGRATION_METHOD_TRAPEZOID:
      area = dt * (old_value + new_value) / 2.0;
      break;
    case INTEGRATION_METHOD_LEFT:
      area = dt * old_value;
      break;
    case INTEGRATION_METHOD_RIGHT:
      area = dt * new_value;
      break;
  }
  this->last_value_ = new_value;
  this->last_update_ = now;
  this->publish_and_save_(this->result_ + area);
}

}  // namespace esphome::integration
