#include "file_sensors.h"
#ifdef USE_FILE

#include <cmath>

#include "esphome/core/log.h"

namespace esphome::file {

ESPHOME_LOG_TAG(TAG, "file");

#ifdef USE_SENSOR
void FileSizeSensor::update() {
  filesystem::FileInfo info;
  const bool is_file = this->file_->stat(info) == filesystem::FsError::FS_ERROR_NONE && !info.is_dir;
  this->publish_state(is_file ? static_cast<float>(info.size) : NAN);
}

void FileSizeSensor::dump_config() {
  LOG_SENSOR("", "File Size", this);
  ESP_LOGCONFIG(TAG, "  Path: %s", this->file_->get_path());
}
#endif

#ifdef USE_BINARY_SENSOR
void FileExistsBinarySensor::dump_config() {
  LOG_BINARY_SENSOR("", "File Exists", this);
  ESP_LOGCONFIG(TAG, "  Path: %s", this->file_->get_path());
}
#endif

}  // namespace esphome::file

#endif
