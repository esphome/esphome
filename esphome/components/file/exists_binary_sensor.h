#pragma once

#include "esphome/core/defines.h"
#if defined(USE_FILE) && defined(USE_BINARY_SENSOR)

#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/core/component.h"
#include "file_ref.h"

namespace esphome::file {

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

}  // namespace esphome::file

#endif
