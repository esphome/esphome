#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

#include "esphome/core/application.h"
#include "esphome/core/helpers.h"

namespace esphome {

// Shared storage format and load/save logic of the slot-based preference backends.
//
// A record is the value's bytes followed by a 32-bit check seeded with the preference's `type` (its hashed key) and
// the value's length. RTC memory (ESP8266, ESP32) and the ESP8266 flash buffer pad the value to whole 32-bit words;
// RP2 packs records at byte offsets. The backends supply only their storage, as a `Store` (see rtc_pref_load()).

/// Size of the check after the value's bytes.
static constexpr size_t RTC_PREF_CHECK_SIZE = 4;

/// Round a byte count up to whole 32-bit words.
inline size_t rtc_pref_bytes_to_words(size_t bytes) { return (bytes + 3) / 4; }

/// Seed of the check of a value of `len` bytes. With the length in it, a record of the same key and another length
/// does not match, even where zero words at its start leave a valid shorter record.
inline uint32_t rtc_pref_seed(uint32_t type, size_t len) { return type ^ static_cast<uint32_t>(len); }

/// One step of the check. (Not a true CRC -- it XORs each word after a Fibonacci-hash multiply.)
inline uint32_t rtc_pref_mix(uint32_t checksum, uint32_t word) {
  // UINT32_C keeps the multiply wrapping at 32 bits regardless of the width of
  // unsigned long, so 64-bit host builds compute the same value as the devices.
  return checksum ^ ((word * UINT32_C(2654435769)) >> 1);
}

/// Check over `size` bytes taken as 32-bit little-endian words, the last one zero padded.
inline uint32_t rtc_pref_checksum(const uint8_t *data, size_t size, uint32_t seed) {
  uint32_t checksum = seed;
  for (size_t i = 0; i < size; i += 4) {
    uint32_t word = 0;
    memcpy(&word, data + i, size - i < 4 ? size - i : 4);
    checksum = rtc_pref_mix(checksum, word);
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

/// RP2 record of firmware before 2027.1.0 at `offset` of `bytes`: the value's bytes and an 8-bit check seeded by
/// the key only, too weak to search for; remove in 2027.7.0. Erased flash is no record, although its check matches
/// for 1 key in 256.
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

/// The heap copy of the platform's preference storage, taken before the first write during setup that replaces
/// another record, so the values still to load find their records; Application::setup() releases it. Bit 0 is set in
/// safe mode, which creates only some values, so its slots belong to other values in the normal layout.
inline uintptr_t rtc_pref_state = 0;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

inline bool rtc_pref_safe_mode() { return rtc_pref_state & 1; }
inline void rtc_pref_set_safe_mode(bool safe_mode) { rtc_pref_state = (rtc_pref_state & ~uintptr_t{1}) | safe_mode; }
inline uint32_t *rtc_pref_snapshot_words() {
  return reinterpret_cast<uint32_t *>(rtc_pref_state & ~uintptr_t{1});  // NOLINT(performance-no-int-to-ptr)
}

/// The copy; with `take` (only during setup), filled by `fill(words)` first if there is none. nullptr when there is
/// none.
const uint8_t *rtc_pref_snapshot(bool take, size_t size_words, void (*fill)(uint32_t *words));
void rtc_pref_release_snapshot();

/// Logs a value that does not fit in the storage, so it is not saved.
void rtc_pref_log_no_room(size_t length);

// A Store is the storage of one backend, as rtc_pref_load() and rtc_pref_save() use it. Offsets are in bytes.
//   static constexpr size_t STEP;        record alignment: 4 on word storage, 1 on RP2
//   static constexpr size_t MAX_RECORD;  largest record, value and check
//   size_t size() const;                 bytes of storage holding records
//   bool kept() const;                   the storage survived the reset (RTC memory: not after a power-on)
//   bool read(size_t at, uint8_t *dest, size_t n) const;   in whole words on word storage
//   bool write(size_t at, const uint8_t *src, size_t n) const;
//   const uint8_t *snapshot(bool take) const;  this storage in rtc_pref_snapshot()
//   bool load_legacy(size_t own, uint32_t type, size_t size, uint8_t *scratch, uint8_t *data, size_t len) const;
//       a record of older firmware, read only in the value's own slot; `scratch` holds MAX_RECORD bytes

/// `len` rounded up to the record alignment: the slot size of a value of `len` bytes.
template<typename Store> constexpr size_t rtc_pref_padded(size_t len) {
  return (len + Store::STEP - 1) / Store::STEP * Store::STEP;
}

/// Whether the storage at `at` holds a record with `seed` of `size` bytes.
template<typename Store> bool rtc_pref_holds_record(const Store &store, size_t at, uint32_t seed, size_t size) {
  uint32_t checksum = seed;
  for (size_t i = 0; i < size; i += 4) {
    uint32_t word = 0;
    if (!store.read(at + i, reinterpret_cast<uint8_t *>(&word), size - i < 4 ? size - i : 4))
      return false;
    checksum = rtc_pref_mix(checksum, word);
  }
  uint32_t check;
  return store.read(at + size, reinterpret_cast<uint8_t *>(&check), sizeof(check)) && check == checksum;
}

/// Writes an encoded record to the value's slot `own`. A write that replaces something other than the value's own
/// record copies the storage first during setup, and is refused in safe mode.
template<typename Store>
bool rtc_pref_write_record(const Store &store, size_t own, uint32_t seed, size_t size, const uint8_t *record) {
  if ((rtc_pref_safe_mode() || !App.is_setup_complete()) && !rtc_pref_holds_record(store, own, seed, size)) {
    if (rtc_pref_safe_mode())
      return false;
    if (store.kept())
      store.snapshot(true);
  }
  return store.write(own, record, size + RTC_PREF_CHECK_SIZE);
}

/// Encodes `len` bytes into a record of `size` bytes and writes it to the value's slot `own`.
template<typename Store>
bool rtc_pref_save(const Store &store, size_t own, uint32_t type, size_t size, const uint8_t *data, size_t len) {
  if (rtc_pref_padded<Store>(len) != size || size + RTC_PREF_CHECK_SIZE > Store::MAX_RECORD ||
      own + size + RTC_PREF_CHECK_SIZE > store.size())
    return false;
  alignas(uint32_t) uint8_t record[Store::MAX_RECORD];
  const uint32_t seed = rtc_pref_seed(type, len);
  rtc_pref_encode_record(record, seed, size, data, len);
  return rtc_pref_write_record(store, own, seed, size, record);
}

/// Loads the value from its slot `own`. On a miss it looks for the record where the previous firmware left it (in
/// the copy taken before this boot overwrote anything, else in the storage), moves it to `own` and retires the old
/// copy; safe mode moves nothing and points `own` at the record instead. Last, a record of older firmware is loaded
/// and rewritten in this format.
template<typename Store>
bool rtc_pref_load(const Store &store, uint16_t &own, uint32_t type, size_t size, uint8_t *data, size_t len) {
  const size_t total = size + RTC_PREF_CHECK_SIZE;
  if (rtc_pref_padded<Store>(len) != size || total > Store::MAX_RECORD || own + total > store.size())
    return false;
  alignas(uint32_t) uint8_t record[Store::MAX_RECORD];
  const uint32_t seed = rtc_pref_seed(type, len);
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
      if (rtc_pref_safe_mode()) {
        own = at;
        return true;
      }
      // Retire the old copy unless the new slot overlaps it or another value has written there
      if (rtc_pref_write_record(store, own, seed, size, record) && (at + total <= own || own + total <= at) &&
          rtc_pref_holds_record(store, at, seed, size)) {
        uint32_t check;
        memcpy(&check, record + size, sizeof(check));
        check = ~check;
        store.write(at + size, reinterpret_cast<const uint8_t *>(&check), sizeof(check));
      }
      return true;
    }
  }
  if (!store.load_legacy(own, type, size, record, data, len))
    return false;
  // Safe mode refuses this: the slot holds no record of this format
  rtc_pref_encode_record(record, seed, size, data, len);
  rtc_pref_write_record(store, own, seed, size, record);
  return true;
}

/// Store::load_legacy() of word storage: firmware before 2027.1.0 left the length out of the check; remove in
/// 2027.7.0.
template<typename Store>
bool rtc_pref_load_unseeded(const Store &store, size_t own, uint32_t type, size_t size, uint8_t *scratch, uint8_t *data,
                            size_t len) {
  return store.read(own, scratch, size + RTC_PREF_CHECK_SIZE) && rtc_pref_decode_record(scratch, type, size, data, len);
}

}  // namespace esphome
