#ifdef USE_RP2

#include <Arduino.h>

#include <hardware/flash.h>
#include <hardware/sync.h>

#include "preferences.h"

#include <cstring>

#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/preferences_rtc.h"

namespace esphome::rp2 {

ESPHOME_LOG_TAG(TAG, "preferences");

static constexpr uint32_t RP2040_FLASH_STORAGE_SIZE = 512;
// The sector keeps the records of firmware before 2027.1.0 (8-bit checks) in its first 512 bytes and this firmware's
// records after them, so values that have not loaded their old record yet find it on any later boot. Older firmware
// erases the whole sector when it saves, so after a downgrade its records are the only ones left.
static constexpr size_t RECORDS_OFFSET = RP2040_FLASH_STORAGE_SIZE;

static bool s_prevent_write = false;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static uint8_t
    s_flash_storage[RP2040_FLASH_STORAGE_SIZE];  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static bool s_flash_dirty = false;               // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

// NOLINTNEXTLINE(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp)
extern "C" uint8_t _EEPROM_start[];

struct Store {
  static constexpr size_t STEP = 1;
  static constexpr size_t MAX_RECORD = RP2040_FLASH_STORAGE_SIZE;
  size_t size() const { return RP2040_FLASH_STORAGE_SIZE; }
  bool kept() const { return true; }
  bool read(size_t at, uint8_t *dest, size_t n) const {
    memcpy(dest, s_flash_storage + at, n);
    return true;
  }
  bool write(size_t at, const uint8_t *src, size_t n) const {
    if (memcmp(s_flash_storage + at, src, n) != 0) {
      memcpy(s_flash_storage + at, src, n);
      s_flash_dirty = true;
    }
    return true;
  }
  const uint8_t *snapshot(bool take) const {
    return rtc_pref_snapshot(take, RP2040_FLASH_STORAGE_SIZE / 4,
                             [](uint32_t *words) { memcpy(words, s_flash_storage, RP2040_FLASH_STORAGE_SIZE); });
  }
};

// The length is mixed into the seed, so a record of the same key and another length never matches
bool RP2PreferenceBackend::save(const uint8_t *data, size_t len) {
  return rtc_pref_save(Store{}, this->offset, rtc_pref_seed_with_length(this->type, len), len, data, len);
}

bool RP2PreferenceBackend::load(uint8_t *data, size_t len) {
  if (rtc_pref_load(Store{}, this->offset, rtc_pref_seed_with_length(this->type, len), len, data, len))
    return true;
  // The value's record in the layout of older firmware, read from the flash sector and rewritten in this format
  if (!rtc_pref_decode_byte_record(_EEPROM_start, RP2040_FLASH_STORAGE_SIZE, this->old_offset, this->type, data, len))
    return false;
  if (!rtc_pref_safe_mode())
    this->save(data, len);
  return true;
}

RP2Preferences::RP2Preferences() : eeprom_sector_(_EEPROM_start) {}

void RP2Preferences::setup() {
  ESP_LOGVV(TAG, "Loading preferences from flash");
  memcpy(s_flash_storage, this->eeprom_sector_ + RECORDS_OFFSET, RP2040_FLASH_STORAGE_SIZE);
}

ESPPreferenceObject RP2Preferences::make_preference(size_t length, uint32_t type) {
  // The slot older firmware gave the value
  const uint32_t old_start = this->old_flash_offset_;
  if (old_start + length + 1 <= RP2040_FLASH_STORAGE_SIZE)
    this->old_flash_offset_ = old_start + length + 1;
  uint32_t start = this->current_flash_offset;
  uint32_t end = start + length + RTC_PREF_CHECK_SIZE;
  if (end > RP2040_FLASH_STORAGE_SIZE) {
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
  if (!s_flash_dirty)
    return true;
  if (s_prevent_write)
    return false;

  ESP_LOGD(TAG, "Saving");
  uint8_t legacy[RP2040_FLASH_STORAGE_SIZE];
  memcpy(legacy, this->eeprom_sector_, sizeof(legacy));
  {
    InterruptLock lock;
    ::rp2040.idleOtherCore();
    const intptr_t sector = (intptr_t) this->eeprom_sector_ - (intptr_t) XIP_BASE;
    flash_range_erase(sector, 4096);
    flash_range_program(sector, legacy, sizeof(legacy));
    flash_range_program(sector + RECORDS_OFFSET, s_flash_storage, RP2040_FLASH_STORAGE_SIZE);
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
