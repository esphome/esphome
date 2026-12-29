#pragma once

#include <cstddef>
#include <cstdint>
#include "esphome/core/helpers.h"

namespace esphome::tflite_model_loader {

/// @brief A RAM buffer for a model, with the 16-byte alignment that TFLite Micro relies on.
class ModelBuffer final {
 public:
  static constexpr size_t ALIGNMENT = 16;

  /// Replace the buffer with an uninitialized one of size bytes; nullptr when that fails.
  /// The default allocator takes PSRAM when available.
  uint8_t *allocate(size_t size, RAMAllocator<uint8_t> allocator = RAMAllocator<uint8_t>()) {
    this->reset();
    if (size > SIZE_MAX - ALIGNMENT)  // a download has the size the server announces
      return nullptr;
    this->storage_ = allocator.make_unique_array_for_overwrite(size + ALIGNMENT - 1);
    if (this->storage_) {
      const auto address = reinterpret_cast<uintptr_t>(this->storage_.get());
      this->data_ = this->storage_.get() + (ALIGNMENT - address % ALIGNMENT) % ALIGNMENT;
    }
    return this->data_;
  }
  void reset() {
    this->storage_.reset();
    this->data_ = nullptr;
  }
  const uint8_t *data() const { return this->data_; }

 protected:
  RAMUniquePtr<uint8_t[]> storage_;
  uint8_t *data_{nullptr};  // the aligned start within storage_, nullptr when there is no buffer
};

}  // namespace esphome::tflite_model_loader
