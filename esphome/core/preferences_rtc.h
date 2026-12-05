#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

#include "esphome/core/application.h"
#include "esphome/core/helpers.h"

namespace esphome {

// Shared storage format for the slot-based preference backends.
//
// A record is the value's bytes followed by a 32-bit check seeded with the preference's `type` (its hashed key) and
// the value's length. RTC memory (ESP8266, ESP32) and the ESP8266 flash buffer pad the value to whole 32-bit words;
// RP2 packs records at byte offsets. The helpers here are platform independent; each backend supplies its own read
// and write primitives and offset allocation.

/// Size of the check after the value's bytes.
static constexpr size_t RTC_PREF_CHECK_SIZE = 4;

/// Round a byte count up to whole 32-bit words.
inline size_t rtc_pref_bytes_to_words(size_t bytes) { return (bytes + 3) / 4; }

/// Seed of the check of a value of `len` bytes. With the length in it, a record of the same key and another length
/// does not match, even where zero words at its start leave a valid shorter record.
inline uint32_t rtc_pref_seed(uint32_t type, size_t len) { return type ^ static_cast<uint32_t>(len); }

/// Check over `size` bytes taken as 32-bit little-endian words, the last one zero padded.
/// (Not a true CRC -- it XORs each word after a Fibonacci-hash multiply.)
inline uint32_t rtc_pref_checksum(const uint8_t *data, size_t size, uint32_t seed) {
  uint32_t checksum = seed;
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
inline void rtc_pref_encode_record(uint8_t *record, uint32_t seed, size_t size, const uint8_t *data, size_t len) {
  memset(record, 0, size);
  memcpy(record, data, len);
  const uint32_t check = rtc_pref_checksum(record, size, seed);
  memcpy(record + size, &check, sizeof(check));
}

/// Verify the check of a record of `size` bytes and, on success, copy `len` bytes out to `data`. Returns false
/// on a mismatch (e.g. the record was never written or RTC memory holds power-on garbage).
inline bool rtc_pref_decode_record(const uint8_t *record, uint32_t seed, size_t size, uint8_t *data, size_t len) {
  uint32_t check;
  memcpy(&check, record + size, sizeof(check));
  if (check != rtc_pref_checksum(record, size, seed))
    return false;
  memcpy(data, record, len);
  return true;
}

/// Set by safe mode, which creates only some values: a record found in another slot is loaded but not moved,
/// because the new slot can belong to a value this boot does not create.
inline bool rtc_pref_safe_mode = false;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

/// Find the first record with `seed` and `size` at a multiple of `step` other than the byte offset `own` in `bytes`,
/// decode it into `data` and return it; nullptr when there is none.
inline const uint8_t *rtc_pref_find(const uint8_t *bytes, size_t size_bytes, size_t step, size_t own, uint32_t seed,
                                    size_t size, uint8_t *data, size_t len) {
  for (size_t offset = 0; offset + size + RTC_PREF_CHECK_SIZE <= size_bytes; offset += step) {
    if (offset != own && rtc_pref_decode_record(bytes + offset, seed, size, data, len))
      return bytes + offset;
  }
  return nullptr;
}

/// rtc_pref_find() in `old`, then move the record to `own` (not in safe mode) and clear the old copy unless it
/// overlaps `own` or was rewritten. `read` and `write` take byte offsets into the live storage, in whole words on
/// word storage. False when there is none or the move fails.
template<typename Read, typename Write>
bool rtc_pref_find_and_move(const uint8_t *old, size_t old_size, size_t step, size_t own, uint32_t seed, size_t size,
                            uint8_t *data, size_t len, Read &&read, Write &&write) {
  const uint8_t *found = rtc_pref_find(old, old_size, step, own, seed, size, data, len);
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

/// Heap copy of the platform's preference storage, taken at the first miss of a boot, before saves and syncs during
/// setup overwrite the records of the previous layout. The platform's ESPPreferences::setup_complete() releases it.
inline uint32_t *rtc_pref_snapshot_words = nullptr;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

inline void rtc_pref_release_snapshot() {
  RAMAllocator<uint32_t>().deallocate(rtc_pref_snapshot_words, 0);
  rtc_pref_snapshot_words = nullptr;
}

/// The snapshot, filled by `fill(words)`, which returns false when the storage cannot be read; nullptr when there is
/// none, including after setup.
template<typename Fill> const uint8_t *rtc_pref_snapshot(size_t size_words, Fill &&fill) {
  if (rtc_pref_snapshot_words == nullptr && !App.is_setup_complete()) {
    rtc_pref_snapshot_words = RAMAllocator<uint32_t>().allocate(size_words);
    if (rtc_pref_snapshot_words != nullptr && !fill(rtc_pref_snapshot_words))
      rtc_pref_release_snapshot();
  }
  return reinterpret_cast<const uint8_t *>(rtc_pref_snapshot_words);
}

}  // namespace esphome
