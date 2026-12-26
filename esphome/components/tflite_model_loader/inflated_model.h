#pragma once

#include "esphome/core/defines.h"

#ifdef USE_TFLITE_MODEL_COMPRESSION

#include <cstddef>
#include <cstdint>
#include "esphome/core/helpers.h"

namespace esphome::tflite_model_loader {

/// @brief The RAM copy of a model stored in flash as a zlib stream.
///
/// TFLite Micro reads the model while it runs, so keep the copy until the
/// interpreter is gone.
class InflatedModel final {
 public:
  /// Inflate into a new 16-byte aligned buffer, in PSRAM when available. False,
  /// with nothing allocated, unless the stream yields exactly model_size bytes.
  bool inflate(const uint8_t *compressed, size_t compressed_size, size_t model_size);
  void reset() {
    this->storage_.reset();
    this->data_ = nullptr;
  }
  /// The inflated model, nullptr when there is none.
  const uint8_t *data() const { return this->data_; }

 protected:
  RAMUniquePtr<uint8_t[]> storage_;
  const uint8_t *data_{nullptr};  // the aligned start within storage_
};

}  // namespace esphome::tflite_model_loader

#endif  // USE_TFLITE_MODEL_COMPRESSION
