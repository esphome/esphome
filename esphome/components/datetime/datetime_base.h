#pragma once

#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "esphome/core/entity_base.h"
#include "esphome/core/time.h"
#ifdef USE_TIME
#include "esphome/components/time/real_time_clock.h"
#endif

namespace esphome::datetime {

class DateTimeBase : public EntityBase {
 public:
  virtual ESPTime state_as_esptime() const = 0;

  template<typename F> void add_on_state_callback(F &&callback) {
    this->state_callback_.add(std::forward<F>(callback));
  }

#ifdef USE_TIME
  void set_rtc(time::RealTimeClock *rtc) { this->rtc_ = rtc; }
  time::RealTimeClock *get_rtc() const { return this->rtc_; }
#endif

 protected:
  EntityCallbackManager<void()> state_callback_;

#ifdef USE_TIME
  time::RealTimeClock *rtc_;
#endif
};

// Bits of the fields a set call sets, passed to validate_date() and validate_time()
static constexpr uint8_t YEAR_SET = 1 << 0;
static constexpr uint8_t MONTH_SET = 1 << 1;
static constexpr uint8_t DAY_SET = 1 << 2;
static constexpr uint8_t HOUR_SET = 1 << 3;
static constexpr uint8_t MINUTE_SET = 1 << 4;
static constexpr uint8_t SECOND_SET = 1 << 5;

// Range checks shared by the set calls, on the fields whose bit is in `set`. A call with any invalid field is
// rejected as a whole, so a bad value never applies only the valid fields. cur_year and cur_month are read only
// when the call leaves that field out.
#if defined(USE_DATETIME_DATE) || defined(USE_DATETIME_DATETIME)
bool validate_date(uint8_t set, uint16_t year, uint8_t month, uint8_t day, const uint16_t &cur_year,
                   const uint8_t &cur_month);
#endif
#if defined(USE_DATETIME_TIME) || defined(USE_DATETIME_DATETIME)
bool validate_time(uint8_t set, uint8_t hour, uint8_t minute, uint8_t second);
#endif

}  // namespace esphome::datetime
