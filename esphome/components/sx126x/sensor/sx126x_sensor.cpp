#include "sx126x_sensor.h"
#include "esphome/core/application.h"
#include "esphome/core/log.h"
#include <algorithm>
#include <cmath>

namespace esphome::sx126x {

ESPHOME_LOG_TAG(TAG, "sx126x.sensor");

void SX126xSensor::loop() {
  const uint32_t now = App.get_loop_component_start_time();
  if (now - this->last_sample_ms_ < this->sample_interval_ms_ || this->samples_.size() == this->samples_.capacity()) {
    return;
  }
  this->last_sample_ms_ = now;
  const float rssi = this->parent_->get_rssi_instant();
  if (!std::isnan(rssi)) {
    this->samples_.push_back(static_cast<int16_t>(lroundf(rssi * 2)));
  }
}

void SX126xSensor::update() {
  if (this->samples_.empty()) {
    // Not listening for the whole interval
    this->noise_floor_sensor_->publish_state(NAN);
    return;
  }
  auto *upper = this->samples_.begin() + this->samples_.size() / 2;
  std::nth_element(this->samples_.begin(), upper, this->samples_.end());
  // In quarter dB: twice the middle sample, or the sum of the two middle samples for an even count
  int sum = *upper * 2;
  if (this->samples_.size() % 2 == 0) {
    sum = *upper + *std::max_element(this->samples_.begin(), upper);
  }
  this->noise_floor_sensor_->publish_state(sum / 4.0f);
  this->samples_.clear();
}

void SX126xSensor::dump_config() {
  ESP_LOGCONFIG(TAG,
                "SX126X Sensor:\n"
                "  Sample Interval: %" PRIu32 " ms",
                this->sample_interval_ms_);
  LOG_UPDATE_INTERVAL(this);
  LOG_SENSOR("  ", "Noise Floor", this->noise_floor_sensor_);
}

}  // namespace esphome::sx126x
