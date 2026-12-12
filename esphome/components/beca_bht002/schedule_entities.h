#pragma once

#include "esphome/core/defines.h"

#include "beca_bht002_climate.h"
#ifdef USE_BECA_BHT002_DATETIME
#include "esphome/components/datetime/time_entity.h"
#endif
#ifdef USE_BECA_BHT002_NUMBER
#include "esphome/components/number/number.h"
#endif

namespace esphome::beca_bht002 {

#ifdef USE_BECA_BHT002_DATETIME
/// Start time of one schedule period, editable with a time picker
class ScheduleTime final : public datetime::TimeEntity {
 public:
  ScheduleTime(BecaBHT002Climate *parent, ScheduleDay day, uint8_t period)
      : parent_(parent), day_(day), period_(period) {}

  /// Publish a start; an unchanged value is skipped unless forced, which resets a rejected edit
  void publish(uint8_t hour, uint8_t minute, bool force) {
    if (!force && this->has_state() && this->hour_ == hour && this->minute_ == minute)
      return;
    this->hour_ = hour;
    this->minute_ = minute;
    this->second_ = 0;
    this->publish_state();
  }

 protected:
  void control(const datetime::TimeCall &call) override {
    // The thermostat publishes the result, accepted or not, so the frontend always shows the real schedule
    this->parent_->set_schedule_period_start(this->day_, this->period_, call.get_hour(), call.get_minute());
  }

  BecaBHT002Climate *parent_;
  ScheduleDay day_;
  uint8_t period_;
};
#endif

#ifdef USE_BECA_BHT002_NUMBER
/// Target temperature of one schedule period
class ScheduleTemperature final : public number::Number {
 public:
  ScheduleTemperature(BecaBHT002Climate *parent, ScheduleDay day, uint8_t period)
      : parent_(parent), day_(day), period_(period) {}

  /// Publish a temperature; an unchanged value is skipped unless forced, which resets a rejected edit
  void publish(float value, bool force) {
    if (!force && this->has_state() && this->state == value)
      return;
    this->publish_state(value);
  }

 protected:
  void control(float value) override {
    this->parent_->set_schedule_period_temperature(this->day_, this->period_, value);
  }

  BecaBHT002Climate *parent_;
  ScheduleDay day_;
  uint8_t period_;
};
#endif

}  // namespace esphome::beca_bht002
