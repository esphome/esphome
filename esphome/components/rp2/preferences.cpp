#ifdef USE_RP2

#include <Arduino.h>

#include <hardware/flash.h>
#include <hardware/sync.h>

#include "preferences.h"

#include <cstring>

#include "esphome/core/application.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/preferences_rtc.h"

namespace esphome::rp2 {

ESPHOME_LOG_TAG(TAG, "preferences");

static constexpr uint32_t RP2040_FLASH_STORAGE_SIZE = 512;
static constexpr size_t STORAGE_WORDS = RP2040_FLASH_STORAGE_SIZE / 4;
// Records sit at byte offsets before the last word, which marks the format. Older firmware stored records with an
// 8-bit check.
static constexpr size_t FORMAT_WORD = STORAGE_WORDS - 1;
static constexpr size_t RECORDS_SIZE = FORMAT_WORD * 4;
static constexpr uint32_t FORMAT_MAGIC = 0x57503252;

static bool s_prevent_write = false;             // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static uint32_t s_flash_storage[STORAGE_WORDS];  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static bool s_flash_dirty = false;               // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static RtcPrefSnapshot s_sector_copy;            // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

// NOLINTNEXTLINE(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp)
extern "C" uint8_t _EEPROM_start;

static uint8_t *storage_bytes() { return reinterpret_cast<uint8_t *>(s_flash_storage); }

static uint8_t calculate_crc(const uint8_t *data, size_t len, uint32_t type) {
  std::array<uint8_t, 4> type_array = decode_value(type);
  return xor_bytes(data, len, xor_bytes(type_array.data(), type_array.size()));
}

// The check is seeded with the length too, so a record of the same key with another length, such as a value
// whose leading zero words would otherwise leave a valid shorter record, does not match
static uint32_t record_seed(uint32_t type, size_t len) { return type ^ static_cast<uint32_t>(len); }

static bool write_bytes(size_t offset, const uint8_t *src, size_t n) {
  uint8_t *dest = storage_bytes() + offset;
  if (memcmp(dest, src, n) != 0) {
    memcpy(dest, src, n);
    s_flash_dirty = true;
  }
  return true;
}

bool RP2PreferenceBackend::save(const uint8_t *data, size_t len) {
  if (this->offset + len + RTC_PREF_CHECK_SIZE > RECORDS_SIZE)
    return false;
  uint8_t record[RECORDS_SIZE];
  rtc_pref_encode_record(record, record_seed(this->type, len), len, data, len);
  return write_bytes(this->offset, record, len + RTC_PREF_CHECK_SIZE);
}

bool RP2PreferenceBackend::load(uint8_t *data, size_t len) {
  if (this->offset + len + RTC_PREF_CHECK_SIZE > RECORDS_SIZE)
    return false;
  if (rtc_pref_decode_record(storage_bytes() + this->offset, record_seed(this->type, len), len, data, len))
    return true;
  // Look where the previous firmware left it, in a copy of the flash sector
  const uint32_t *copy =
      s_sector_copy.get(reinterpret_cast<const volatile uint32_t *>(&_EEPROM_start), STORAGE_WORDS, true);
  if (rtc_pref_find_and_move(reinterpret_cast<const uint8_t *>(copy), RECORDS_SIZE, 1, this->offset,
                             record_seed(this->type, len), len, data, len, rtc_pref_memory_reader(s_flash_storage),
                             write_bytes))
    return true;
  // A sector of older firmware: the 8-bit check is too weak to search, so read only the value's own slot
  if (copy == nullptr || copy[FORMAT_WORD] == FORMAT_MAGIC)
    return false;
  const auto *old = reinterpret_cast<const uint8_t *>(copy);
  const size_t end = this->old_offset + len;
  if (end >= RP2040_FLASH_STORAGE_SIZE || old[end] != calculate_crc(old + this->old_offset, len, this->type))
    return false;
  memcpy(data, old + this->old_offset, len);
  return rtc_pref_safe_mode || this->save(data, len);
}

RP2Preferences::RP2Preferences() : eeprom_sector_(&_EEPROM_start) {}

void RP2Preferences::setup() {
  ESP_LOGVV(TAG, "Loading preferences from flash");
  memcpy(s_flash_storage, this->eeprom_sector_, RP2040_FLASH_STORAGE_SIZE);
}

ESPPreferenceObject RP2Preferences::make_preference(size_t length, uint32_t type) {
  // The slot older firmware gave the value, which counted in bytes
  const uint32_t old_start = this->old_flash_offset_;
  if (old_start + length + 1 <= RP2040_FLASH_STORAGE_SIZE)
    this->old_flash_offset_ = old_start + length + 1;
  uint32_t start = this->current_flash_offset;
  uint32_t end = start + length + RTC_PREF_CHECK_SIZE;
  if (end > RECORDS_SIZE) {
    return {};
  }
  auto *pref = new RP2PreferenceBackend();  // NOLINT(cppcoreguidelines-owning-memory)
  pref->offset = start;
  pref->old_offset = old_start;
  pref->type = type;
  this->current_flash_offset = end;
  return ESPPreferenceObject(pref);
}

bool RP2Preferences::sync() {
  // Every value of a full boot has moved to its slot, so the sector is in the new format from here on
  if (App.is_setup_complete() && !rtc_pref_safe_mode)
    s_flash_storage[FORMAT_WORD] = FORMAT_MAGIC;
  if (!s_flash_dirty)
    return true;
  if (s_prevent_write)
    return false;

  ESP_LOGD(TAG, "Saving");

  {
    InterruptLock lock;
    ::rp2040.idleOtherCore();
    flash_range_erase((intptr_t) this->eeprom_sector_ - (intptr_t) XIP_BASE, 4096);
    flash_range_program((intptr_t) this->eeprom_sector_ - (intptr_t) XIP_BASE,
                        reinterpret_cast<const uint8_t *>(s_flash_storage), RP2040_FLASH_STORAGE_SIZE);
    ::rp2040.resumeOtherCore();
  }

  s_flash_dirty = false;
  return true;
}

bool RP2Preferences::reset() {
  ESP_LOGD(TAG, "Erasing storage");
  {
    InterruptLock lock;
    ::rp2040.idleOtherCore();
    flash_range_erase((intptr_t) this->eeprom_sector_ - (intptr_t) XIP_BASE, 4096);
    ::rp2040.resumeOtherCore();
  }
  s_prevent_write = true;
  return true;
}

static RP2Preferences s_preferences;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

bool RP2PreferenceBackend::sync() { return get_preferences()->sync(); }

RP2Preferences *get_preferences() { return &s_preferences; }

void setup_preferences() {
  s_preferences.setup();
  global_preferences = &s_preferences;
}
void preferences_prevent_write(bool prevent) { s_prevent_write = prevent; }

}  // namespace esphome::rp2

namespace esphome {
ESPPreferences *global_preferences;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
}  // namespace esphome

#endif  // USE_RP2
