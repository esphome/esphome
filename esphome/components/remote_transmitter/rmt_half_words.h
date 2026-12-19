#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdlib>

#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/word_access.h"

namespace esphome::remote_transmitter {

/// RMT half symbol `index` of an RmtHalfWords buffer, read through a whole-word load.
inline uint16_t rmt_half_at(const void *data, size_t index) ESPHOME_ALWAYS_INLINE;
inline uint16_t rmt_half_at(const void *data, size_t index) {
  return word_load(static_cast<const uint32_t *>(data) + index / 2) >> ((index % 2) * 16);
}

/// The part of std::vector<Half> the transmitter uses, packing two 16-bit half symbols per word (low half first)
/// in a word_only_alloc() buffer that grows on demand and keeps its capacity. A failed growth empties it until clear().
template<typename Half> class RmtHalfWords {
 public:
  RmtHalfWords() = default;
  RmtHalfWords(const RmtHalfWords &) = delete;
  RmtHalfWords &operator=(const RmtHalfWords &) = delete;
  ~RmtHalfWords() { free(this->words_); }  // NOLINT(cppcoreguidelines-no-malloc)

  void clear() {
    this->size_ = 0;
    this->failed_ = false;
  }
  void reserve(size_t halves) {
    if (!this->failed_ && halves > this->capacity_)
      this->grow_(halves);
  }
  void push_back(Half half) {
    if (this->failed_ ||
        (this->size_ == this->capacity_ && !this->grow_(this->capacity_ < 16 ? 16 : this->capacity_ * 2)))
      return;
    uint32_t *word = this->words_ + this->size_ / 2;
    word_store(word, this->size_ % 2 == 0 ? half.val : (word_load(word) | uint32_t(half.val) << 16));
    this->size_++;
  }
  const void *data() const { return this->words_; }
  size_t size() const { return this->size_; }
  size_t capacity() const { return this->capacity_; }

 protected:
  bool grow_(size_t halves) {
    const size_t words = (halves + 1) / 2;
    auto *grown = word_only_alloc<uint32_t>(words);
    if (grown == nullptr) {
      ESP_LOGE("remote_transmitter", "Out of memory for %u RMT symbols", static_cast<unsigned>(halves));
      this->size_ = 0;
      this->failed_ = true;
      return false;
    }
    for (size_t i = 0; i < (this->size_ + 1) / 2; i++)
      word_store(grown + i, word_load(this->words_ + i));
    free(this->words_);  // NOLINT(cppcoreguidelines-no-malloc)
    this->words_ = grown;
    this->capacity_ = words * 2;
    return true;
  }

  uint32_t *words_{nullptr};
  size_t capacity_{0};
  size_t size_{0};
  bool failed_{false};
};

}  // namespace esphome::remote_transmitter
