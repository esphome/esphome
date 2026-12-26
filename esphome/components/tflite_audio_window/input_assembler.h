#pragma once

#include "esphome/core/helpers.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace esphome::tflite_audio_window {

/// @brief Collects feature slices into the input of a model, and says when the model should run.
///
/// Without an interval, the slices fill the input in order and the model runs once per full stride, as a
/// streaming model needs. With an interval, the latest `slices` slices are kept here, and the model runs on them
/// every `interval` slices once they are all there, for a model without internal state. The window is separate
/// from the input, since the interpreter may reuse the input tensor.
class InputAssembler {
 public:
  /// Slices per inference. A zero interval runs once per full stride. False when memory for the window is short.
  bool init(size_t slices, size_t slice_size, uint8_t interval) {
    this->slices_ = slices;
    this->slice_size_ = slice_size;
    this->interval_ = interval;
    this->window_.reset();
    this->reset();
    if (interval == 0)
      return true;
    this->window_ = RAMAllocator<int8_t>().make_unique_array_for_overwrite(slices * slice_size);
    return this->window_ != nullptr;
  }
  /// Forget the slices seen so far, as after a reload.
  void reset() {
    this->step_ = 0;
    this->filled_ = 0;
    this->since_inference_ = 0;
  }
  void release() { this->window_.reset(); }

  /// Add one slice. True when `input` holds what the model should run on now.
  bool add(int8_t *input, const int8_t *slice) {
    if (this->interval_ == 0) {
      std::memcpy(input + this->slice_size_ * this->step_, slice, this->slice_size_);
      if (++this->step_ < this->slices_)
        return false;
      this->step_ = 0;
      return true;
    }
    if (this->window_ == nullptr)
      return false;  // released, or never given memory
    // Drop the oldest slice and append the new one.
    const size_t kept = (this->slices_ - 1) * this->slice_size_;
    std::memmove(this->window_.get(), this->window_.get() + this->slice_size_, kept);
    std::memcpy(this->window_.get() + kept, slice, this->slice_size_);
    if (this->filled_ < this->slices_)
      this->filled_++;
    if (this->since_inference_ < this->interval_)
      this->since_inference_++;
    if (this->filled_ < this->slices_ || this->since_inference_ < this->interval_)
      return false;
    this->since_inference_ = 0;
    std::memcpy(input, this->window_.get(), kept + this->slice_size_);
    return true;
  }

 protected:
  RAMUniquePtr<int8_t[]> window_;  // only with an interval
  size_t slices_{1};
  size_t slice_size_{0};
  size_t step_{0};             // slices already in the input, without an interval
  size_t filled_{0};           // slices held by the window
  size_t since_inference_{0};  // slices added since the model last ran
  uint8_t interval_{0};
};

/// True when a quantized output counts 256ths of a probability, which is how the detector reads its raw values.
inline bool is_probability_quantization(bool is_int8, float scale, int zero_point) {
  return std::fabs(scale - 1.0f / 256.0f) < 1e-6f && zero_point == (is_int8 ? INT8_MIN : 0);
}

/// The probability, 0-255, of one class of a model output. An int8 output has the same 1/256 scale as a uint8 one,
/// offset by its zero point of -128.
inline uint8_t class_probability(const uint8_t *output, size_t index) { return output[index]; }
inline uint8_t class_probability(const int8_t *output, size_t index) {
  return static_cast<uint8_t>(output[index] - INT8_MIN);
}

}  // namespace esphome::tflite_audio_window
