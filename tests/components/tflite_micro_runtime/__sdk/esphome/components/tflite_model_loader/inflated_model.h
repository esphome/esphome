#pragma once

// Only the runtime test takes the double: a combined build has the real header on the same path.
#ifndef TFLITE_RUNTIME_TEST_DOUBLES
#include_next "esphome/components/tflite_model_loader/inflated_model.h"
#else

#include <cstddef>
#include <cstdint>
#include "esphome/components/tflite_model_loader/engine.h"

namespace esphome::tflite_model_loader {

/// Stands in for the ROM decoder; engine.inflated_copies counts the buffers still held.
class InflatedModel {
 public:
  ~InflatedModel() { this->reset(); }
  bool inflate(const uint8_t *, size_t, size_t) {
    this->reset();
    auto &engine = tflite_runtime_testing::engine;
    this->held_ = engine.inflate_succeeds;
    if (this->held_)
      ++engine.inflated_copies;
    return this->held_;
  }
  void reset() {
    if (this->held_)
      --tflite_runtime_testing::engine.inflated_copies;
    this->held_ = false;
  }
  const uint8_t *data() const { return this->held_ ? &this->byte_ : nullptr; }

 protected:
  uint8_t byte_{0};
  bool held_{false};
};

}  // namespace esphome::tflite_model_loader

#endif  // TFLITE_RUNTIME_TEST_DOUBLES
