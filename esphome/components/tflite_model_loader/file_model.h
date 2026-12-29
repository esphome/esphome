#pragma once

#include "esphome/core/defines.h"

#ifdef USE_TFLITE_MODEL_FILESYSTEM

#include <cstddef>
#include <cstdint>
#include "model_buffer.h"

namespace esphome::tflite_model_loader {

/// @brief The RAM copy of a model on a filesystem, such as an SD card. Keep it until the interpreter is gone.
class FileModel final {
 public:
  /// Read the file into a new 16-byte aligned buffer, in PSRAM when available.
  /// False, with nothing allocated, unless the file holds exactly model_size bytes.
  bool read(const char *path, size_t model_size);
  void reset() { this->buffer_.reset(); }
  const uint8_t *data() const { return this->buffer_.data(); }

 protected:
  ModelBuffer buffer_;
};

}  // namespace esphome::tflite_model_loader

#endif  // USE_TFLITE_MODEL_FILESYSTEM
