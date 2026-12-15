#pragma once

#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "esphome/core/entity_base.h"
#include "esphome/core/optional.h"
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

// Range checks shared by the set calls. A call with any invalid field is rejected as a whole, so a bad value
// never applies only the valid fields.
#if defined(USE_DATETIME_DATE) || defined(USE_DATETIME_DATETIME)
bool validate_date(optional<uint16_t> year, optional<uint8_t> month, optional<uint8_t> day, uint16_t cur_year,
                   uint8_t cur_month);
#endif
#if defined(USE_DATETIME_TIME) || defined(USE_DATETIME_DATETIME)
bool validate_time(optional<uint8_t> hour, optional<uint8_t> minute, optional<uint8_t> second);
#endif

}  // namespace esphome::datetime
