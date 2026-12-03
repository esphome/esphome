#include "datetime_base.h"
#include "esphome/core/log.h"

namespace esphome::datetime {

ESPHOME_LOG_TAG(TAG, "datetime");

#if defined(USE_DATETIME_DATE) || defined(USE_DATETIME_DATETIME)
bool validate_date(uint8_t set, uint16_t year, uint8_t month, uint8_t day, const uint16_t &cur_year,
                   const uint8_t &cur_month) {
  if ((set & YEAR_SET) && (year < 1970 || year > 3000)) {
    ESP_LOGE(TAG, "Year must be between 1970 and 3000");
    return false;
  }
  if ((set & MONTH_SET) && (month < 1 || month > 12)) {
    ESP_LOGE(TAG, "Month must be between 1 and 12");
    return false;
  }
  if (!(set & DAY_SET))
    return true;
  const uint8_t m = (set & MONTH_SET) ? month : cur_month;
  const uint16_t y = (set & YEAR_SET) ? year : cur_year;
  if (m == 0) {
    ESP_LOGE(TAG, "Month must be set to validate day");
    return false;
  }
  if (y == 0) {
    ESP_LOGE(TAG, "Year must be set to validate day");
    return false;
  }
  const uint8_t max_day = days_in_month(m, y);
  if (day == 0 || day > max_day) {
    ESP_LOGE(TAG, "Day must be between 1 and %d for month %d", max_day, m);
    return false;
  }
  return true;
}
#endif

#if defined(USE_DATETIME_TIME) || defined(USE_DATETIME_DATETIME)
bool validate_time(uint8_t set, uint8_t hour, uint8_t minute, uint8_t second) {
  if ((set & HOUR_SET) && hour > 23) {
    ESP_LOGE(TAG, "Hour must be between 0 and 23");
    return false;
  }
  if ((set & MINUTE_SET) && minute > 59) {
    ESP_LOGE(TAG, "Minute must be between 0 and 59");
    return false;
  }
  if ((set & SECOND_SET) && second > 59) {
    ESP_LOGE(TAG, "Second must be between 0 and 59");
    return false;
  }
  return true;
}
#endif

}  // namespace esphome::datetime
