#pragma once

// Only this suite's test takes the double: a combined build has the real header on the same path.
#ifndef TFLITE_HTTP_RUNTIME_TEST_DOUBLES
#include_next "esphome/components/tflite_model_loader/http_model.h"
#else

#include <cstddef>
#include <cstdint>
#include <thread>
#include "tflite_http_runtime_engine.h"
#include "esphome/components/http_request/http_request.h"

namespace esphome::tflite_model_loader {

class HttpModel final {
 public:
  bool download(http_request::HttpRequestComponent * /*http_request*/, const char * /*url*/) {
    auto &engine = tflite_http_runtime_testing::engine;
    ++engine.downloads;
    while (engine.hold_download)
      std::this_thread::yield();
    this->held_ = engine.download_succeeds;
    if (this->held_)
      ++engine.models;
    return this->held_;
  }
  void reset() {
    if (this->held_)
      --tflite_http_runtime_testing::engine.models;
    this->held_ = false;
  }
  const uint8_t *data() const { return this->held_ ? &this->byte_ : nullptr; }
  size_t size() const { return this->held_ ? 1 : 0; }

 protected:
  uint8_t byte_{0};
  bool held_{false};
};

}  // namespace esphome::tflite_model_loader

#endif  // TFLITE_HTTP_RUNTIME_TEST_DOUBLES
