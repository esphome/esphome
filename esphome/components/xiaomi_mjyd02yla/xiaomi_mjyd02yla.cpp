#include "xiaomi_mjyd02yla.h"
#include "esphome/core/log.h"

namespace esphome::xiaomi_mjyd02yla {

ESPHOME_LOG_TAG(TAG, "xiaomi_mjyd02yla");

void XiaomiMJYD02YLA::dump_child_config() {
  ESP_LOGCONFIG(TAG, "Xiaomi MJYD02YL-A");
  this->dump_bindkey_(TAG);
  LOG_BINARY_SENSOR("  ", "Motion", this);
  LOG_BINARY_SENSOR("  ", "Light", this->light_binary_sensor_);
  this->dump_sub_sensors_(TAG);
}

void XiaomiMJYD02YLA::publish_result(const xiaomi_ble::XiaomiParseResult &res) {
  publish_optional(this->idle_time_sensor_, res.idle_time);
  publish_optional(this->battery_level_sensor_, res.battery_level);
  publish_optional(this->illuminance_sensor_, res.illuminance);
  publish_optional(this->light_binary_sensor_, res.is_light);
  if (res.has_motion.has_value())
    this->publish_state(*res.has_motion);
}

}  // namespace esphome::xiaomi_mjyd02yla
