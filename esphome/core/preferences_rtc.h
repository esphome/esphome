#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

#include "esphome/core/helpers.h"

namespace esphome {

// Shared storage format for the slot-based preference backends.
//
// A record is the value's bytes followed by a 32-bit check seeded with the preference's `type` (its hashed key).
// RTC memory (ESP8266, ESP32) and the ESP8266 flash buffer pad the value to whole 32-bit words; RP2 packs records
// at byte offsets. The helpers here are platform independent; each backend supplies its own read and write
// primitives and offset allocation.

/// Size of the check after the value's bytes.
static constexpr size_t RTC_PREF_CHECK_SIZE = 4;

/// Round a byte count up to whole 32-bit words.
inline size_t rtc_pref_bytes_to_words(size_t bytes) { return (bytes + 3) / 4; }

/// Check over `size` bytes taken as 32-bit little-endian words, the last one zero padded, seeded with `type`.
/// (Not a true CRC -- it XORs each word after a Fibonacci-hash multiply -- but the algorithm is kept as-is for
/// compatibility with records written by old firmware.)
inline uint32_t rtc_pref_checksum(const uint8_t *data, size_t size, uint32_t type) {
  uint32_t checksum = type;
  for (size_t i = 0; i < size; i += 4) {
    uint32_t word = 0;
    memcpy(&word, data + i, size - i < 4 ? size - i : 4);
    // UINT32_C keeps the multiply wrapping at 32 bits regardless of the width of
    // unsigned long, so 64-bit host builds compute the same value as the devices.
    checksum ^= (word * UINT32_C(2654435769)) >> 1;
  }
  return checksum;
}

/// Encode `len` data bytes into `record`: `size` bytes, zero padded after the data, then the check.
inline void rtc_pref_encode_record(uint8_t *record, uint32_t type, size_t size, const uint8_t *data, size_t len) {
  memset(record, 0, size);
  memcpy(record, data, len);
  const uint32_t check = rtc_pref_checksum(record, size, type);
  memcpy(record + size, &check, sizeof(check));
}

/// Verify the check of a record of `size` bytes and, on success, copy `len` bytes out to `data`. Returns false
/// on a mismatch (e.g. the record was never written or RTC memory holds power-on garbage).
inline bool rtc_pref_decode_record(const uint8_t *record, uint32_t type, size_t size, uint8_t *data, size_t len) {
  uint32_t check;
  memcpy(&check, record + size, sizeof(check));
  if (check != rtc_pref_checksum(record, size, type))
    return false;
  memcpy(data, record, len);
  return true;
}

/// Encode `len` data bytes into `buffer`: length_words data words and a trailing checksum word.
inline void rtc_pref_encode(uint32_t *buffer, uint32_t type, uint8_t length_words, const uint8_t *data, size_t len) {
  rtc_pref_encode_record(reinterpret_cast<uint8_t *>(buffer), type, length_words * 4u, data, len);
}

/// Decode a record of length_words data words and a trailing checksum word, see rtc_pref_decode_record().
inline bool rtc_pref_decode(const uint32_t *buffer, uint32_t type, uint8_t length_words, uint8_t *data, size_t len) {
  return rtc_pref_decode_record(reinterpret_cast<const uint8_t *>(buffer), type, length_words * 4u, data, len);
}

/// Set by safe mode, which creates only some values: a record found in another slot is loaded but not moved,
/// because the new slot can belong to a value this boot does not create.
inline bool rtc_pref_safe_mode = false;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

/// Find the first record of `type` and `size` at a multiple of `step` other than the byte offset `own` in `bytes`,
/// decode it into `data` and return it; nullptr when there is none or `bytes` is nullptr. A value added or
/// removed above a value moves its slot, and the check is seeded with the type, so another value's record does
/// not match.
inline const uint8_t *rtc_pref_find(const uint8_t *bytes, size_t size_bytes, size_t step, size_t own, uint32_t type,
                                    size_t size, uint8_t *data, size_t len) {
  for (size_t offset = 0; bytes != nullptr && offset + size + RTC_PREF_CHECK_SIZE <= size_bytes; offset += step) {
    if (offset != own && rtc_pref_decode_record(bytes + offset, type, size, data, len))
      return bytes + offset;
  }
  return nullptr;
}

/// rtc_pref_find() in `old`, the storage as the previous firmware left it, then move the record found to `own`
/// with `write(offset, src, n)` on the live storage, so it is not lost when another value saves over its old slot,
/// unless this boot creates only some values (see rtc_pref_safe_mode). False when there is none or the move fails.
template<typename Write>
bool rtc_pref_find_and_move(const uint8_t *old, size_t old_size, size_t step, size_t own, uint32_t type, size_t size,
                            uint8_t *data, size_t len, Write &&write) {
  const uint8_t *found = rtc_pref_find(old, old_size, step, own, type, size, data, len);
  return found != nullptr && (rtc_pref_safe_mode || write(own, found, size + RTC_PREF_CHECK_SIZE));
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
