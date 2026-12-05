#include "duty_time_sensor.h"
#include "esphome/core/hal.h"
#include "esphome/core/optional.h"

namespace esphome::duty_time_sensor {

ESPHOME_LOG_TAG(TAG, "duty_time_sensor");

#ifdef USE_BINARY_SENSOR
void DutyTimeSensor::set_sensor(binary_sensor::BinarySensor *const sensor) {
  // Every change, the first state too: an on_state callback skips it unless trigger_on_initial_state is set
  sensor->add_full_state_callback([this](optional<bool> /*previous*/, optional<bool> state) {
    if (state.has_value())
      this->process_state_(*state);
  });
}
#endif

void DutyTimeSensor::start() {
  if (!this->last_state_)
    this->process_state_(true);
}

void DutyTimeSensor::stop() {
  if (this->last_state_)
    this->process_state_(false);
}

void DutyTimeSensor::update() {
  if (this->last_state_)
    this->process_state_(true);
}

void DutyTimeSensor::loop() {
  const bool state = this->func_();

  if (state != this->last_state_)
    this->process_state_(state);
}

void DutyTimeSensor::setup() {
  uint32_t seconds = 0;

#ifdef USE_DUTY_TIME_PREFERENCES
  if (this->restore_) {
    this->pref_ = this->make_entity_preference<uint32_t>();
    this->pref_.load(&seconds);
  }
#endif

  this->set_value(seconds);
  // Only a lambda is polled; a binary sensor source reports through its callback
  if (this->func_ == nullptr)
    this->disable_loop();
}

void DutyTimeSensor::set_value(const uint32_t sec) {
  this->last_time_ = 0;
  if (this->last_state_)
    this->last_time_ = millis();  // last time with 0 ms correction
  this->publish_and_save_(sec, 0);
}

void DutyTimeSensor::process_state_(const bool state) {
  const uint32_t now = millis();

  if (this->last_state_) {
    // update or falling edge
    const uint32_t tm = now - this->last_time_;
    const uint32_t ms = tm % 1000;

    this->publish_and_save_(this->total_sec_ + tm / 1000, ms);
    this->last_time_ = now - ms;  // store time with ms correction

    if (!state) {
      // falling edge
      this->last_time_ = ms;  // temporary store ms correction only
      this->last_state_ = false;

      PUBLISH_STATE(this->last_duty_time_sensor_, (now - this->edge_time_) * 1e-3f);
    }

  } else if (state) {
    // rising edge
    this->last_time_ = now - this->last_time_;  // store time with ms correction
    this->edge_time_ = now;                     // store turn-on start time
    this->last_state_ = true;
  }
}

void DutyTimeSensor::publish_and_save_(const uint32_t sec, const uint32_t ms) {
  this->total_sec_ = sec;
  this->publish_state(sec + ms * 1e-3f);

#ifdef USE_DUTY_TIME_PREFERENCES
  if (this->restore_)
    this->pref_.save(&sec);
#endif
}

void DutyTimeSensor::dump_config() {
  ESP_LOGCONFIG(TAG,
                "Duty Time:\n"
                "  Update Interval: %" PRId32 "ms\n"
                "  Restore: %s",
                this->get_update_interval(), ONOFF(this->restore_));
  LOG_SENSOR("  ", "Duty Time Sensor:", this);
  LOG_SENSOR("  ", "Last Duty Time Sensor:", this->last_duty_time_sensor_);
}

}  // namespace esphome::duty_time_sensor
