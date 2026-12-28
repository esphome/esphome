#pragma once

#include "esphome/core/defines.h"

#ifdef USE_TFLITE_MODEL_COMPRESSION

#include <cstddef>
#include <cstdint>
#include "model_buffer.h"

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
  void reset() { this->buffer_.reset(); }
  /// The inflated model, nullptr when there is none.
  const uint8_t *data() const { return this->buffer_.data(); }

 protected:
  ModelBuffer buffer_;
};

}  // namespace esphome::tflite_model_loader

#endif  // USE_TFLITE_MODEL_COMPRESSION
