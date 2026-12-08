#pragma once

#include "esphome/core/defines.h"
#if defined(USE_FILE) && defined(USE_SENSOR)

#include "esphome/components/sensor/sensor.h"
#include "esphome/core/component.h"
#include "file_ref.h"

namespace esphome::file {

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

}  // namespace esphome::file

#endif
