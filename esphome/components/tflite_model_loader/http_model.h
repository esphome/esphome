#pragma once

#include "esphome/core/defines.h"

#ifdef USE_TFLITE_MODEL_DOWNLOAD

#include <cstddef>
#include <cstdint>
#include "esphome/components/http_request/http_request.h"
#include "model_buffer.h"

namespace esphome::tflite_model_loader {

/// @brief The PSRAM copy of a model downloaded over HTTP(S). Nothing is written to flash.
///
/// TFLite Micro reads the model while it runs, so keep the copy until the
/// interpreter is gone.
class HttpModel final {
 public:
  /// Download the model into a new 16-byte aligned PSRAM buffer, sized from the response.
  /// False, with nothing allocated, when that fails. Blocks: call it from a worker task.
  bool download(http_request::HttpRequestComponent *http_request, const char *url);
  void reset() {
    this->buffer_.reset();
    this->size_ = 0;
  }
  /// The model, nullptr when there is none.
  const uint8_t *data() const { return this->buffer_.data(); }
  size_t size() const { return this->size_; }

 protected:
  bool read_(http_request::HttpContainer *container, uint32_t timeout_ms);

  ModelBuffer buffer_;
  size_t size_{0};
};

}  // namespace esphome::tflite_model_loader

#endif  // USE_TFLITE_MODEL_DOWNLOAD
