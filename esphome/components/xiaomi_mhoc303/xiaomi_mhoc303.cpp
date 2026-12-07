#include "xiaomi_mhoc303.h"
#include "esphome/core/log.h"

namespace esphome::xiaomi_mhoc303 {

ESPHOME_LOG_TAG(TAG, "xiaomi_mhoc303");

void XiaomiMHOC303::dump_child_config() {
  ESP_LOGCONFIG(TAG, "Xiaomi MHOC303");
  this->dump_sub_sensors_(TAG);
}

void XiaomiMHOC303::publish_result(const xiaomi_ble::XiaomiParseResult &res) {
  publish_optional(this->temperature_sensor_, res.temperature);
  publish_optional(this->humidity_sensor_, res.humidity);
  publish_optional(this->battery_level_sensor_, res.battery_level);
}

}  // namespace esphome::xiaomi_mhoc303
