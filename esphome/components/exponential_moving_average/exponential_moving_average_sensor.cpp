#include "exponential_moving_average_sensor.h"
#include "esphome/core/application.h"
#include "esphome/core/log.h"
#include "esphome/core/progmem.h"

#include <cmath>

namespace esphome::exponential_moving_average {

ESPHOME_LOG_TAG(TAG, "exponential_moving_average");

// Indexed by TimeWeighting
PROGMEM_STRING_TABLE(TimeWeightingStrings, "new", "previous", "linear");

const LogString *time_weighting_to_string(TimeWeighting weighting) {
  return TimeWeightingStrings::get_log_str(weighting, TIME_WEIGHTING_NEW);
}

ScaledDuration scale_duration(uint32_t ms) {
  if (ms < 1000)
    return {static_cast<float>(ms), LOG_STR("ms"), 0};
  if (ms < 60 * 1000)
    return {ms / 1000.0f, LOG_STR("s"), 1};
  if (ms < 60 * 60 * 1000)
    return {ms / (60 * 1000.0f), LOG_STR("min"), 1};
  return {ms / (60 * 60 * 1000.0f), LOG_STR("h"), 1};
}

void ExponentialMovingAverageSensor::setup() {
#ifdef USE_EXPONENTIAL_MOVING_AVERAGE_PREFERENCES
  if (this->restore_) {
    this->pref_ = this->make_entity_preference<float>();
    float restored;
    if (this->pref_.load(&restored) && std::isfinite(restored)) {
      this->accumulator_ = restored;
      this->publish_state(restored);
    }
  }
#endif
  const uint32_t now = App.get_loop_component_start_time();
  this->last_update_ = now;
  this->source_->add_on_state_callback(
      [this](float value) { this->process_(value, App.get_loop_component_start_time()); });
  // The source may have published during its own setup(), before the callback was added.
  if (this->source_->has_state())
    this->process_(this->source_->state, now);
}

void ExponentialMovingAverageSensor::dump_config() {
  LOG_SENSOR("", "Exponential Moving Average Sensor", this);
  if (this->time_constant_ms_ != 0) {
    const ScaledDuration time_constant = scale_duration(this->time_constant_ms_);
    ESP_LOGCONFIG(TAG,
                  "  Time Constant: %.*f %s\n"
                  "  Time Weighting: %s",
                  time_constant.decimals, time_constant.value, LOG_STR_ARG(time_constant.unit),
                  LOG_STR_ARG(time_weighting_to_string(this->time_weighting_)));
  } else {
    ESP_LOGCONFIG(TAG, "  Alpha: %.3f", this->alpha_);
  }
  ESP_LOGCONFIG(TAG, "  Restore: %s", YESNO(this->restore_));
}

void ExponentialMovingAverageSensor::reset() { this->publish_and_save_(NAN); }

void ExponentialMovingAverageSensor::process_(float value, uint32_t now) {
  if (std::isnan(value))
    return;
  // After a reboot the downtime is unknown, so the first interval is measured from setup().
  const uint32_t dt = now - this->last_update_;
  this->last_update_ = now;
  const float previous = this->previous_value_;
  this->previous_value_ = value;
  if (std::isnan(this->accumulator_)) {
    this->publish_and_save_(value);
    return;
  }
  if (this->time_constant_ms_ == 0) {
    this->publish_and_save_(this->alpha_ * value + (1.0f - this->alpha_) * this->accumulator_);
    return;
  }
  // Computed in double with expm1(): when the interval is short compared to the time constant, the weights are
  // tiny and float rounding of exp() would swamp them.
  const double x = static_cast<double>(dt) / this->time_constant_ms_;
  // The share of the old average replaced during this interval.
  const double gain = -std::expm1(-x);
  const double average = this->accumulator_;
  // After a reboot there is no previous reading, so only the new value can be used.
  const TimeWeighting weighting = std::isnan(previous) ? TIME_WEIGHTING_NEW : this->time_weighting_;
  double result;
  switch (weighting) {
    case TIME_WEIGHTING_PREVIOUS:
      result = average + gain * (previous - average);
      break;
    case TIME_WEIGHTING_LINEAR: {
      // Exact result for a value moving in a straight line from the previous reading to the new one.
      const double weight_new = x > 0.0 ? (x + std::expm1(-x)) / x : 0.0;
      result = average + (gain - weight_new) * (previous - average) + weight_new * (value - average);
      break;
    }
    default:
      result = average + gain * (value - average);
      break;
  }
  this->publish_and_save_(static_cast<float>(result));
}

void ExponentialMovingAverageSensor::publish_and_save_(float value) {
  this->accumulator_ = value;
  this->publish_state(value);
#ifdef USE_EXPONENTIAL_MOVING_AVERAGE_PREFERENCES
  if (this->restore_)
    this->pref_.save(&value);
#endif
}

}  // namespace esphome::exponential_moving_average
