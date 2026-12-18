#include "ruuvitag.h"
#include "esphome/core/log.h"

namespace esphome::ruuvitag {

ESPHOME_LOG_TAG(TAG, "ruuvitag");

void RuuviTag::dump_child_config() {
  ESP_LOGCONFIG(TAG, "RuuviTag");
  LOG_SUB_SENSORS(this);
}

}  // namespace esphome::ruuvitag
