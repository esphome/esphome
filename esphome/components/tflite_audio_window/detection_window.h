#pragma once

#include "esphome/core/helpers.h"

#include <cstddef>
#include <cstdint>

namespace esphome::tflite_audio_window {

/// @brief Sliding average of a streaming model's probabilities, with a cool-off after each reset.
///
/// Probabilities and the cutoff are quantized to 0-255. The behaviour follows micro_wake_word, so a model
/// trained for it keeps its tuning values.
class DetectionWindow {
 public:
  /// Feature slices with a low probability needed after a reset before the next detection.
  static constexpr int16_t COOL_OFF_FEATURES = 100;

  /// Allocate the window, with a size of at least 1. False when there is no memory for it, and then the window
  /// stays empty: it holds nothing and detects nothing.
  bool init(size_t size) {
    this->probabilities_.reset();
    this->size_ = 0;
    this->probabilities_ = RAMAllocator<uint8_t>().make_unique_array_for_overwrite(size);
    if (this->probabilities_ == nullptr) {
      this->reset();
      return false;
    }
    this->size_ = size;
    this->reset();
    return true;
  }
  void reset() {
    for (size_t i = 0; i < this->size_; i++)
      this->probabilities_[i] = 0;
    this->last_ = 0;
    this->cool_off_ = COOL_OFF_FEATURES;
    this->unread_ = false;
  }
  /// Store the output of one inference.
  void add(uint8_t probability) {
    if (this->size_ == 0)
      return;
    this->last_ = (this->last_ + 1) % this->size_;
    this->probabilities_[this->last_] = probability;
    this->unread_ = true;
  }
  /// Count one feature slice toward the cool-off, which only advances while the model is below the cutoff.
  void count_feature(uint8_t cutoff) {
    if (this->size_ == 0)
      return;
    const uint8_t latest = this->probabilities_[this->last_];
    if (this->cool_off_ > 0 && (latest < cutoff || latest == 0))
      this->cool_off_--;
  }
  /// True while the average is above the cutoff, with no cool-off: how a voice activity model gates.
  bool exceeds(uint8_t cutoff) const { return this->sum_() > static_cast<uint32_t>(cutoff) * this->size_; }
  uint8_t maximum() const {
    uint8_t highest = 0;
    for (size_t i = 0; i < this->size_; i++)
      highest = this->probabilities_[i] > highest ? this->probabilities_[i] : highest;
    return highest;
  }
  /// True when a new probability lifts the average above the cutoff.
  bool detect(uint8_t cutoff) {
    if (!this->unread_ || this->cool_off_ > 0)
      return false;
    this->unread_ = false;
    return this->sum_() > static_cast<uint32_t>(cutoff) * this->size_;
  }
  uint8_t average() const { return this->size_ == 0 ? 0 : static_cast<uint8_t>(this->sum_() / this->size_); }

 protected:
  uint32_t sum_() const {
    uint32_t sum = 0;
    for (size_t i = 0; i < this->size_; i++)
      sum += this->probabilities_[i];
    return sum;
  }

  RAMUniquePtr<uint8_t[]> probabilities_;
  size_t size_{0};
  size_t last_{0};
  int16_t cool_off_{COOL_OFF_FEATURES};
  bool unread_{false};
};

}  // namespace esphome::tflite_audio_window
