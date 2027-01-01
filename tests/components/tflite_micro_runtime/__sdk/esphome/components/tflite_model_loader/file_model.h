#pragma once

// Only the runtime test takes the double: a combined build has the real header on the same path.
#ifndef TFLITE_RUNTIME_TEST_DOUBLES
#include_next "esphome/components/tflite_model_loader/file_model.h"
#else

#include <cstddef>
#include <cstdint>
#include "esphome/components/tflite_model_loader/engine.h"

namespace esphome::tflite_model_loader {

/// Stands in for the filesystem reader; engine.file_copies counts the copies still held.
class FileModel {
 public:
  ~FileModel() { this->reset(); }
  bool read(const char *, size_t) {
    this->reset();
    auto &engine = tflite_runtime_testing::engine;
    this->held_ = engine.file_read_succeeds;
    if (this->held_)
      ++engine.file_copies;
    return this->held_;
  }
  void reset() {
    if (this->held_)
      --tflite_runtime_testing::engine.file_copies;
    this->held_ = false;
  }
  const uint8_t *data() const { return this->held_ ? &this->byte_ : nullptr; }

 protected:
  uint8_t byte_{0};
  bool held_{false};
};

}  // namespace esphome::tflite_model_loader

#endif  // TFLITE_RUNTIME_TEST_DOUBLES
