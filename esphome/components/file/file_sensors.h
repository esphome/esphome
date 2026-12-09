#pragma once

#include "esphome/core/defines.h"
#ifdef USE_FILE

#include "esphome/core/component.h"
#include "file_ref.h"
#ifdef USE_SENSOR
#include "esphome/components/sensor/sensor.h"
#endif
#ifdef USE_BINARY_SENSOR
#include "esphome/components/binary_sensor/binary_sensor.h"
#endif

namespace esphome::file {

#ifdef USE_SENSOR
/// The size of a file in bytes; unknown when there is no file, or the path names a directory.
class FileSizeSensor final : public sensor::Sensor, public PollingComponent {
 public:
  explicit FileSizeSensor(FileRef *file) : file_(file) {}

  void setup() override { this->update(); }
  void update() override;
  void dump_config() override;

 protected:
  FileRef *file_;
};
#endif

#ifdef USE_BINARY_SENSOR
/// On while a file or directory exists at the path.
class FileExistsBinarySensor final : public binary_sensor::BinarySensor, public PollingComponent {
 public:
  explicit FileExistsBinarySensor(FileRef *file) : file_(file) {}

  void setup() override { this->update(); }
  void update() override { this->publish_state(this->file_->exists()); }
  void dump_config() override;

 protected:
  FileRef *file_;
};
#endif

}  // namespace esphome::file

#endif
