#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

#include "esphome/core/application.h"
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

/// rtc_pref_find() in `old`, the storage as the previous firmware left it, then move the record found to `own`,
/// unless this boot creates only some values (see rtc_pref_safe_mode), and clear the old copy so that a later
/// layout change cannot load it once it is out of date. The copy is left alone when it overlaps the new slot or
/// another value has written there since. `read(offset, dest, n)` and `write(offset, src, n)` access the live
/// storage at byte offsets; on word storage they are always whole words. False when there is none or the move
/// fails.
template<typename Read, typename Write>
bool rtc_pref_find_and_move(const uint8_t *old, size_t old_size, size_t step, size_t own, uint32_t type, size_t size,
                            uint8_t *data, size_t len, Read &&read, Write &&write) {
  const uint8_t *found = rtc_pref_find(old, old_size, step, own, type, size, data, len);
  if (found == nullptr)
    return false;
  if (rtc_pref_safe_mode)
    return true;
  const size_t record = size + RTC_PREF_CHECK_SIZE;
  if (!write(own, found, record))
    return false;
  const size_t from = found - old;
  if (from < own + record && own < from + record)
    return true;
  for (size_t i = 0; i < record; i += 4) {
    uint32_t live;
    const size_t n = record - i < 4 ? record - i : 4;
    if (!read(from + i, reinterpret_cast<uint8_t *>(&live), n) || memcmp(&live, found + i, n) != 0)
      return true;
  }
  uint32_t check;
  memcpy(&check, found + size, sizeof(check));
  check = ~check;
  write(from + size, reinterpret_cast<const uint8_t *>(&check), sizeof(check));
  return true;
}

/// `read` for rtc_pref_find_and_move() over live storage that is plain memory.
inline auto rtc_pref_memory_reader(const void *live) {
  return [live](size_t offset, uint8_t *dest, size_t n) {
    memcpy(dest, static_cast<const uint8_t *>(live) + offset, n);
    return true;
  };
}

/// Copy of preference storage as the previous firmware left it, for rtc_pref_find(). A value that saves during
/// setup writes its slot, and with a value added above it that slot holds the old record of a value that loads
/// later; on flash a sync during setup (safe mode, factory reset) writes that to the sector. So the copy is taken
/// at the first record of the boot not found in its own slot. It lives on the heap
/// only during setup: get() returns nullptr once setup is complete, and the copy is freed then.
class RtcPrefSnapshot {
 public:
  /// The copy, taken from `live` at the first call with `take` set; nullptr when none was taken or setup is
  /// complete.
  const uint32_t *get(const volatile uint32_t *live, size_t size_words, bool take) {
    return this->get(size_words, take, [live, size_words](uint32_t *words) {
      // Word by word: ESP8266 RTC memory takes only 32-bit accesses
      for (size_t i = 0; i < size_words; i++)
        words[i] = live[i];
      return true;
    });
  }
  /// As above, filled by `fill(words)`, which returns false when the storage cannot be read.
  template<typename Fill> const uint32_t *get(size_t size_words, bool take, Fill &&fill) {
    if (App.is_setup_complete())
      return nullptr;
    if (this->words_ == nullptr && take) {
      this->words_ = RAMAllocator<uint32_t>().allocate(size_words);
      if (this->words_ == nullptr || !fill(this->words_)) {
        this->release();
        return nullptr;
      }
      App.scheduler.set_interval(this, 1000, [this]() {
        if (App.is_setup_complete())
          this->release();
      });
    }
    return this->words_;
  }
  void release() {
    RAMAllocator<uint32_t>().deallocate(this->words_, 0);
    this->words_ = nullptr;
    App.scheduler.cancel_interval(this);
  }

 protected:
  uint32_t *words_{nullptr};
};

}  // namespace esphome
