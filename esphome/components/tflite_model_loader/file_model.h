#pragma once

#include "esphome/core/defines.h"

#ifdef USE_TFLITE_MODEL_FILESYSTEM

#include <cstddef>
#include <cstdint>
#include "esphome/core/helpers.h"

namespace esphome::tflite_model_loader {

/// @brief The RAM copy of a model read from a mounted filesystem, such as an SD card.
///
/// TFLite Micro reads the model while it runs, so keep the copy until the
/// interpreter is gone.
class FileModel final {
 public:
  /// Read the file into a new 16-byte aligned buffer, in PSRAM when available.
  /// False, with nothing allocated, unless the file holds exactly model_size bytes.
  bool read(const char *path, size_t model_size);
  void reset() {
    this->storage_.reset();
    this->data_ = nullptr;
  }
  /// The model, nullptr when there is none.
  const uint8_t *data() const { return this->data_; }

 protected:
  RAMUniquePtr<uint8_t[]> storage_;
  const uint8_t *data_{nullptr};  // the aligned start within storage_
};

}  // namespace esphome::tflite_model_loader

#endif  // USE_TFLITE_MODEL_FILESYSTEM
