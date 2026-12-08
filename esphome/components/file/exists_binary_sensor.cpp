#include "exists_binary_sensor.h"
#if defined(USE_FILE) && defined(USE_BINARY_SENSOR)

#include "esphome/core/log.h"

namespace esphome::file {

ESPHOME_LOG_TAG(TAG, "file.binary_sensor");

void FileExistsBinarySensor::dump_config() {
  LOG_BINARY_SENSOR("", "File Exists", this);
  ESP_LOGCONFIG(TAG, "  Path: %s", this->file_->get_path());
}

}  // namespace esphome::file

#endif
