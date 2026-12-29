#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "esphome/core/application.h"
#include "esphome/core/helpers.h"

namespace esphome {

// Record format and load/save logic shared by the slot-based preference backends.
// A record is the value's bytes, zero padded to the slot size, followed by a 32-bit check.

static constexpr size_t RTC_PREF_CHECK_SIZE = 4;

/// Round a byte count up to whole 32-bit words.
inline size_t rtc_pref_bytes_to_words(size_t bytes) { return (bytes + 3) / 4; }

/// Check over `size` bytes as little-endian 32-bit words, the last one zero padded.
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

/// Mixes the length in, so keys whose low bits differ like their lengths (`Lamp 0`, `Lamp 5`) still differ.
inline uint32_t rtc_pref_seed_with_length(uint32_t type, size_t len) {
  return type ^ (static_cast<uint32_t>(len) * UINT32_C(2654435769));
}

/// Encode `len` data bytes into `record`: `size` bytes then the check.
inline void rtc_pref_encode_record(uint8_t *record, uint32_t seed, size_t size, const uint8_t *data, size_t len) {
  memset(record, 0, size);
  memcpy(record, data, len);
  const uint32_t check = rtc_pref_checksum(record, size, seed);
  memcpy(record + size, &check, sizeof(check));
}

/// Whether the check of a record of `size` bytes matches.
inline bool rtc_pref_record_valid(const uint8_t *record, uint32_t seed, size_t size) {
  uint32_t check;
  memcpy(&check, record + size, sizeof(check));
  return check == rtc_pref_checksum(record, size, seed);
}

/// Verify the check of a record of `size` bytes and, on success, copy `len` bytes out to `data`.
inline bool rtc_pref_decode_record(const uint8_t *record, uint32_t seed, size_t size, uint8_t *data, size_t len) {
  if (!rtc_pref_record_valid(record, seed, size))
    return false;
  memcpy(data, record, len);
  return true;
}

/// RP2 record of firmware before 2027.1.0, with an 8-bit check; remove in 2027.7.0.
/// Erased flash is rejected: its check matches for 1 key in 256.
inline bool rtc_pref_decode_byte_record(const uint8_t *bytes, size_t bytes_size, size_t offset, uint32_t type,
                                        uint8_t *data, size_t len) {
  const std::array<uint8_t, 4> key = decode_value(type);
  if (offset + len >= bytes_size || bytes[offset + len] != xor_bytes(bytes + offset, len, xor_bytes(key.data(), 4)))
    return false;
  bool erased = true;
  for (size_t i = offset; i <= offset + len; i++)
    erased &= bytes[i] == 0xFF;
  if (erased)
    return false;
  memcpy(data, bytes + offset, len);
  return true;
}

/// Pointer to the setup-time copy of the storage, with bit 0 set in safe mode. Safe mode loads but never moves a
/// record: it creates only some values, so the new slot can belong to one it skipped.
inline uintptr_t rtc_pref_state = 0;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

inline bool rtc_pref_safe_mode() { return rtc_pref_state & 1; }
inline void rtc_pref_set_safe_mode(bool safe_mode) { rtc_pref_state = (rtc_pref_state & ~uintptr_t{1}) | safe_mode; }
inline uint32_t *rtc_pref_snapshot_words() {
  return reinterpret_cast<uint32_t *>(rtc_pref_state & ~uintptr_t{1});  // NOLINT(performance-no-int-to-ptr)
}

/// The copy, or nullptr; `take` creates it with `fill` if missing.
const uint8_t *rtc_pref_snapshot(bool take, size_t size_words, void (*fill)(uint32_t *words));
void rtc_pref_release_snapshot();

// A Store provides, with offsets in bytes:
//   STEP (record alignment), MAX_RECORD (value and check), size(), kept() (survived the reset),
//   read(at, dest, n), write(at, src, n) (whole words on word storage) and snapshot(take).

/// Slot size of a value of `len` bytes.
template<typename Store> constexpr size_t rtc_pref_padded(size_t len) {
  return (len + Store::STEP - 1) / Store::STEP * Store::STEP;
}

template<typename Store>
bool rtc_pref_save(const Store &store, size_t own, uint32_t seed, size_t size, const uint8_t *data, size_t len) {
  const size_t total = size + RTC_PREF_CHECK_SIZE;
  if (rtc_pref_padded<Store>(len) != size || total > Store::MAX_RECORD || own + total > store.size())
    return false;
  alignas(uint32_t) uint8_t record[Store::MAX_RECORD];
  // During setup, copy the storage before replacing anything but this value's own record
  if (!App.is_setup_complete() && store.kept() &&
      !(store.read(own, record, total) && rtc_pref_record_valid(record, seed, size)))
    store.snapshot(true);
  rtc_pref_encode_record(record, seed, size, data, len);
  return store.write(own, record, total);
}

/// Loads the value from slot `own`; on a miss, finds the record another slot holds, moves it to `own` and retires
/// the old copy. The search reads the copy taken before the first setup write over another record, else live storage.
template<typename Store>
bool rtc_pref_load(const Store &store, size_t own, uint32_t seed, size_t size, uint8_t *data, size_t len) {
  const size_t total = size + RTC_PREF_CHECK_SIZE;
  if (rtc_pref_padded<Store>(len) != size || total > Store::MAX_RECORD || own + total > store.size())
    return false;
  alignas(uint32_t) uint8_t record[Store::MAX_RECORD];
  if (store.read(own, record, total) && rtc_pref_decode_record(record, seed, size, data, len))
    return true;
  if (store.kept()) {
    const uint8_t *old = store.snapshot(false);
    for (size_t at = 0; at + total <= store.size(); at += Store::STEP) {
      if (old != nullptr) {
        memcpy(record, old + at, total);
      } else if (!store.read(at, record, total)) {
        continue;
      }
      if (at == own || !rtc_pref_decode_record(record, seed, size, data, len))
        continue;
      if (rtc_pref_safe_mode())
        return true;
      // Retire the old copy unless its check lies inside the new record or another value has written there
      uint32_t check;
      memcpy(&check, record + size, sizeof(check));
      uint32_t live;
      // `own` missed, so the move replaces something else
      if (!App.is_setup_complete())
        store.snapshot(true);
      if (store.write(own, record, total) && (at + total <= own || at + size >= own + total) &&
          store.read(at + size, reinterpret_cast<uint8_t *>(&live), sizeof(live)) && live == check) {
        check = ~check;
        store.write(at + size, reinterpret_cast<const uint8_t *>(&check), sizeof(check));
      }
      return true;
    }
  }
  return false;
}

}  // namespace esphome
