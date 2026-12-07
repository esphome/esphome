#include "datetime_base.h"
#include "esphome/core/log.h"

namespace esphome::datetime {

ESPHOME_LOG_TAG(TAG, "datetime");

#if defined(USE_DATETIME_DATE) || defined(USE_DATETIME_DATETIME)
bool validate_date(optional<uint16_t> year, optional<uint8_t> month, optional<uint8_t> day, uint16_t cur_year,
                   uint8_t cur_month) {
  if (year.has_value() && (*year < 1970 || *year > 3000)) {
    ESP_LOGE(TAG, "Year must be between 1970 and 3000");
    return false;
  }
  if (month.has_value() && (*month < 1 || *month > 12)) {
    ESP_LOGE(TAG, "Month must be between 1 and 12");
    return false;
  }
  if (!day.has_value())
    return true;
  const uint8_t m = month.value_or(cur_month);
  const uint16_t y = year.value_or(cur_year);
  if (m == 0) {
    ESP_LOGE(TAG, "Month must be set to validate day");
    return false;
  }
  if (y == 0) {
    ESP_LOGE(TAG, "Year must be set to validate day");
    return false;
  }
  const uint8_t max_day = days_in_month(m, y);
  if (*day == 0 || *day > max_day) {
    ESP_LOGE(TAG, "Day must be between 1 and %d for month %d", max_day, m);
    return false;
  }
  return true;
}
#endif

#if defined(USE_DATETIME_TIME) || defined(USE_DATETIME_DATETIME)
bool validate_time(optional<uint8_t> hour, optional<uint8_t> minute, optional<uint8_t> second) {
  if (hour.has_value() && *hour > 23) {
    ESP_LOGE(TAG, "Hour must be between 0 and 23");
    return false;
  }
  if (minute.has_value() && *minute > 59) {
    ESP_LOGE(TAG, "Minute must be between 0 and 59");
    return false;
  }
  if (second.has_value() && *second > 59) {
    ESP_LOGE(TAG, "Second must be between 0 and 59");
    return false;
  }
  return true;
}
#endif

}  // namespace esphome::datetime
