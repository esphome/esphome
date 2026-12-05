#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

#include "esphome/core/helpers.h"

namespace esphome {

// Shared storage format for word-addressable preference backends.
//
// Several platforms persist preferences as a buffer of 32-bit words followed by a
// single checksum word, seeded with the preference's `type` (its hashed key). This
// format is used for RTC user memory (ESP8266, ESP32) and for the ESP8266
// flash-emulation buffer. The helpers here are platform independent; each backend
// supplies its own word read/write primitives and offset allocation.

/// Round a byte count up to whole 32-bit words.
inline size_t rtc_pref_bytes_to_words(size_t bytes) { return (bytes + 3) / 4; }

/// Compute the integrity checksum over [first, last), seeded with `type`.
/// Iterates over 32-bit words; the result is stored as the trailing word of a record.
/// (Not a true CRC -- it XORs each word after a Fibonacci-hash multiply -- but the
/// algorithm is kept as-is for compatibility with records written by old firmware.)
template<class It> uint32_t rtc_pref_calculate_checksum(It first, It last, uint32_t type) {
  uint32_t checksum = type;
  while (first != last) {
    // UINT32_C keeps the multiply wrapping at 32 bits regardless of the width of
    // unsigned long, so 64-bit host builds compute the same value as the devices.
    checksum ^= (*first++ * UINT32_C(2654435769)) >> 1;
  }
  return checksum;
}

/// Encode `len` data bytes into `buffer` (length_words data words + 1 trailing checksum word).
/// `buffer` must have capacity for at least `length_words + 1` words. Trailing padding in
/// the final data word is zeroed so the checksum is deterministic.
inline void rtc_pref_encode(uint32_t *buffer, uint32_t type, uint8_t length_words, const uint8_t *data, size_t len) {
  memset(buffer, 0, (static_cast<size_t>(length_words) + 1) * sizeof(uint32_t));
  memcpy(buffer, data, len);
  buffer[length_words] = rtc_pref_calculate_checksum(buffer, buffer + length_words, type);
}

/// Verify the checksum of a record held in `buffer` (length_words data words + 1 checksum
/// word) and, on success, copy `len` bytes out to `data`. Returns false on checksum mismatch
/// (e.g. the record was never written or RTC memory holds power-on garbage).
inline bool rtc_pref_decode(const uint32_t *buffer, uint32_t type, uint8_t length_words, uint8_t *data, size_t len) {
  if (buffer[length_words] != rtc_pref_calculate_checksum(buffer, buffer + length_words, type)) {
    return false;
  }
  memcpy(data, buffer, len);
  return true;
}

/// Set by safe mode, which creates only some values: a record found in another slot is loaded but not moved,
/// because the new slot can belong to a value this boot does not create.
inline bool rtc_pref_safe_mode = false;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

/// Find the first record of `type` and `length_words` at an offset other than `own` in `words`, decode it into
/// `data` and return it; nullptr when there is none or `words` is nullptr. A value added or removed above a
/// value moves its slot, and the checksum covers the type and length, so another value's record does not match.
inline const uint32_t *rtc_pref_find(const uint32_t *words, size_t size_words, size_t own, uint32_t type,
                                     uint8_t length_words, uint8_t *data, size_t len) {
  for (size_t offset = 0; words != nullptr && offset + length_words < size_words; offset++) {
    if (offset != own && rtc_pref_decode(words + offset, type, length_words, data, len))
      return words + offset;
  }
  return nullptr;
}

/// rtc_pref_find(), then move the record found to `own` with `move(found)`, so it is not lost when another value
/// saves over its old slot, unless this boot creates only some values (see rtc_pref_safe_mode). False when there
/// is none or the move fails.
template<typename Move>
bool rtc_pref_find_and_move(const uint32_t *words, size_t size_words, size_t own, uint32_t type, uint8_t length_words,
                            uint8_t *data, size_t len, Move &&move) {
  const uint32_t *found = rtc_pref_find(words, size_words, own, type, length_words, data, len);
  return found != nullptr && (rtc_pref_safe_mode || move(found));
}

/// Copy of RTC preference memory as the previous firmware left it, for rtc_pref_find(). A value that saves
/// during setup writes its slot at once, and with a value added above it that slot holds the old record of
/// a value that loads later, so the copy is taken at the first record of the boot not found in its own slot.
/// It lives on the heap only until release() after setup.
class RtcPrefSnapshot {
 public:
  /// The copy, taken from `live` at the first call with `take` set; nullptr when none was taken.
  const uint32_t *get(const volatile uint32_t *live, size_t size_words, bool take) {
    if (this->words_ == nullptr && take) {
      this->words_ = RAMAllocator<uint32_t>().allocate(size_words);
      // Word by word: ESP8266 RTC memory takes only 32-bit accesses
      for (size_t i = 0; this->words_ != nullptr && i < size_words; i++)
        this->words_[i] = live[i];
    }
    return this->words_;
  }
  void release() {
    RAMAllocator<uint32_t>().deallocate(this->words_, 0);
    this->words_ = nullptr;
  }

 protected:
  uint32_t *words_{nullptr};
};

}  // namespace esphome
