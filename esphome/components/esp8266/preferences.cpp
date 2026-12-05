#ifdef USE_ESP8266

#include <c_types.h>
extern "C" {
#include "spi_flash.h"
#include <user_interface.h>

// Reset info the Arduino core copies from the SDK at boot
extern struct rst_info resetInfo;
}

#include "preferences.h"
#include "rtc_layout.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/preferences_rtc.h"

#include <cstring>

namespace esphome::esp8266 {

ESPHOME_LOG_TAG(TAG, "preferences");

static constexpr uint32_t ESP_RTC_USER_MEM_START = 0x60001200;
static constexpr uint32_t ESP_RTC_USER_MEM_SIZE_WORDS = RTC_USER_MEM_WORDS;
static constexpr uint32_t ESP_RTC_USER_MEM_SIZE_BYTES = ESP_RTC_USER_MEM_SIZE_WORDS * 4;

// RTC memory layout (sizes come from const.py through codegen):
// - Eboot region:  RTC words 0-31   (reserved, mapped from preference offset 78-109)
// - Normal region: RTC words 32-109 (mapped from preference offset 0-77)
// - Crash handler: RTC words 110-127 (reserved for crash_handler.cpp backtrace data)
static constexpr uint32_t RTC_EBOOT_REGION_WORDS = ESP8266_PREFERENCES_RTC_EBOOT_WORDS;
static constexpr uint32_t RTC_NORMAL_REGION_WORDS = ESP8266_PREFERENCES_RTC_NORMAL_WORDS;
static constexpr uint32_t PREF_TOTAL_WORDS = RTC_EBOOT_REGION_WORDS + RTC_NORMAL_REGION_WORDS;  // 110
static_assert(PREF_TOTAL_WORDS <= RTC_CRASH_BASE - RTC_SYSTEM_USER_BASE,
              "preference regions overlap the crash handler's RTC words");

// Maximum preference size in words (limited by uint8_t length_words field)
static constexpr uint32_t MAX_PREFERENCE_WORDS = 255;

#define ESP_RTC_USER_MEM ((uint32_t *) ESP_RTC_USER_MEM_START)

// Smaller without restore_from_flash, when only explicit flash preferences live here
static constexpr uint32_t ESP8266_FLASH_STORAGE_SIZE = ESP8266_PREFERENCES_FLASH_WORDS;

static uint32_t
    s_flash_storage[ESP8266_FLASH_STORAGE_SIZE];  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static bool s_prevent_write = false;              // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static bool s_flash_dirty = false;                // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

static inline bool esp_rtc_user_mem_read(uint32_t index, uint32_t *dest) {
  if (index >= ESP_RTC_USER_MEM_SIZE_WORDS) {
    return false;
  }
  // NOLINTNEXTLINE(performance-no-int-to-ptr,clang-analyzer-core.FixedAddressDereference,clang-analyzer-optin.core.FixedAddressDereference)
  *dest = ESP_RTC_USER_MEM[index];
  return true;
}

static inline bool esp_rtc_user_mem_write(uint32_t index, uint32_t value) {
  if (index >= ESP_RTC_USER_MEM_SIZE_WORDS) {
    return false;
  }
  if (index < RTC_EBOOT_REGION_WORDS && s_prevent_write) {
    return false;
  }

  auto *ptr = &ESP_RTC_USER_MEM[index];  // NOLINT(performance-no-int-to-ptr)
  // NOLINTNEXTLINE(clang-analyzer-core.FixedAddressDereference,clang-analyzer-optin.core.FixedAddressDereference)
  *ptr = value;
  return true;
}

extern "C" uint32_t _SPIFFS_end;  // NOLINT

static uint32_t get_esp8266_flash_sector() {
  union {
    uint32_t *ptr;
    uint32_t uint;
  } data{};
  data.ptr = &_SPIFFS_end;
  return (data.uint - 0x40200000) / SPI_FLASH_SEC_SIZE;
}
static uint32_t get_esp8266_flash_address() { return get_esp8266_flash_sector() * SPI_FLASH_SEC_SIZE; }

static bool read_flash_sector(uint32_t *dest) {
  InterruptLock lock;
  return spi_flash_read(get_esp8266_flash_address(), dest, ESP8266_FLASH_STORAGE_SIZE * 4) == SPI_FLASH_RESULT_OK;
}

static bool save_to_flash(size_t offset, const uint32_t *data, size_t len) {
  for (uint32_t i = 0; i < len; i++) {
    uint32_t j = offset + i;
    if (j >= ESP8266_FLASH_STORAGE_SIZE)
      return false;
    uint32_t v = data[i];
    uint32_t *ptr = &s_flash_storage[j];
    if (*ptr != v)
      s_flash_dirty = true;
    *ptr = v;
  }
  return true;
}

static bool load_from_flash(size_t offset, uint32_t *data, size_t len) {
  for (size_t i = 0; i < len; i++) {
    uint32_t j = offset + i;
    if (j >= ESP8266_FLASH_STORAGE_SIZE)
      return false;
    data[i] = s_flash_storage[j];
  }
  return true;
}

static bool save_to_rtc(size_t offset, const uint32_t *data, size_t len) {
  for (uint32_t i = 0; i < len; i++) {
    if (!esp_rtc_user_mem_write(offset + i, data[i]))
      return false;
  }
  return true;
}

static bool load_from_rtc(size_t offset, uint32_t *data, size_t len) {
  for (uint32_t i = 0; i < len; i++) {
    if (!esp_rtc_user_mem_read(offset + i, &data[i]))
      return false;
  }
  return true;
}

// Maximum buffer for any single preference - bounded by storage sizes.
// Flash prefs: bounded by ESP8266_FLASH_STORAGE_SIZE (128 or 64 words).
// RTC prefs: bounded by RTC_NORMAL_REGION_WORDS (78) - a single pref can't span both RTC regions.
static constexpr size_t PREF_MAX_BUFFER_WORDS =
    ESP8266_FLASH_STORAGE_SIZE > RTC_NORMAL_REGION_WORDS ? ESP8266_FLASH_STORAGE_SIZE : RTC_NORMAL_REGION_WORDS;

static bool save_words(bool in_flash, size_t offset, const uint32_t *data, size_t len) {
  return in_flash ? save_to_flash(offset, data, len) : save_to_rtc(offset, data, len);
}

static bool load_words(bool in_flash, size_t offset, uint32_t *data, size_t len) {
  return in_flash ? load_from_flash(offset, data, len) : load_from_rtc(offset, data, len);
}

// RTC memory holds garbage after a power-on, and a deep sleep wake runs the same firmware, so neither is searched
static bool rtc_kept() { return resetInfo.reason != REASON_DEFAULT_RST && resetInfo.reason != REASON_DEEP_SLEEP_AWAKE; }

// The slot search copy holds the flash sector, then RTC memory when it was kept
static constexpr size_t FLASH_BYTES = ESP8266_FLASH_STORAGE_SIZE * 4;
static constexpr size_t RTC_BYTES = PREF_TOTAL_WORDS * 4;

static bool fill_snapshot(uint32_t *words) {
  if (rtc_kept())
    load_from_rtc(0, words + ESP8266_FLASH_STORAGE_SIZE, PREF_TOTAL_WORDS);
  return read_flash_sector(words);
}

bool ESP8266PreferenceBackend::save(const uint8_t *data, size_t len) {
  if (rtc_pref_bytes_to_words(len) != this->length_words)
    return false;
  const size_t buffer_size = static_cast<size_t>(this->length_words) + 1;
  if (buffer_size > PREF_MAX_BUFFER_WORDS)
    return false;
  uint32_t buffer[PREF_MAX_BUFFER_WORDS];
  rtc_pref_encode_record(reinterpret_cast<uint8_t *>(buffer), rtc_pref_seed(this->type, len), this->length_words * 4u,
                         data, len);
  return save_words(this->in_flash, this->offset, buffer, buffer_size);
}

bool ESP8266PreferenceBackend::load(uint8_t *data, size_t len) {
  if (rtc_pref_bytes_to_words(len) != this->length_words)
    return false;
  const size_t buffer_size = static_cast<size_t>(this->length_words) + 1;
  if (buffer_size > PREF_MAX_BUFFER_WORDS)
    return false;
  uint32_t buffer[PREF_MAX_BUFFER_WORDS];
  if (!load_words(this->in_flash, this->offset, buffer, buffer_size))
    return false;
  const auto *record = reinterpret_cast<const uint8_t *>(buffer);
  const size_t size = this->length_words * 4u;
  const uint32_t seed = rtc_pref_seed(this->type, len);
  if (rtc_pref_decode_record(record, seed, size, data, len))
    return true;
  // Look where the previous firmware left it
  const bool kept = rtc_kept();
  if (this->in_flash || kept) {
    const uint8_t *old = rtc_pref_snapshot((FLASH_BYTES + (kept ? RTC_BYTES : 0)) / 4, fill_snapshot);
    if (old != nullptr && rtc_pref_find_and_move(
                              this->in_flash ? old : old + FLASH_BYTES, this->in_flash ? FLASH_BYTES : RTC_BYTES, 4,
                              this->offset * 4u, seed, size, data, len,
                              [this](size_t at, uint8_t *dest, size_t n) {
                                return load_words(this->in_flash, at / 4, reinterpret_cast<uint32_t *>(dest), n / 4);
                              },
                              [this](size_t at, const uint8_t *src, size_t n) {
                                return save_words(this->in_flash, at / 4, reinterpret_cast<const uint32_t *>(src),
                                                  n / 4);
                              }))
      return true;
  }
  // Firmware before 2027.1.0 left the length out of the check; remove in 2027.7.0
  return rtc_pref_decode_record(record, this->type, size, data, len) && (rtc_pref_safe_mode || this->save(data, len));
}

void ESP8266Preferences::setup_complete() { rtc_pref_release_snapshot(); }

void ESP8266Preferences::setup() {
  ESP_LOGVV(TAG, "Loading preferences from flash");
  read_flash_sector(s_flash_storage);
}

ESPPreferenceObject ESP8266Preferences::make_preference(size_t length, uint32_t type, bool in_flash) {
  const uint32_t length_words = rtc_pref_bytes_to_words(length);
  if (length_words > MAX_PREFERENCE_WORDS) {
    ESP_LOGE(TAG, "Preference too large: %u words", static_cast<unsigned int>(length_words));
    return {};
  }

  const uint32_t total_words = length_words + 1;  // +1 for checksum
  uint16_t offset;

  if (in_flash) {
    if (this->current_flash_offset + total_words > ESP8266_FLASH_STORAGE_SIZE)
      return {};
    offset = static_cast<uint16_t>(this->current_flash_offset);
    this->current_flash_offset += total_words;
  } else {
    uint32_t start = this->current_offset;
    bool in_normal = start < RTC_NORMAL_REGION_WORDS;
    // Normal: offset 0-77 maps to RTC offset 32-109
    // Eboot: offset 78-109 maps to RTC offset 0-31
    if (in_normal && start + total_words > RTC_NORMAL_REGION_WORDS) {
      // start is in normal but end is not -> switch to Eboot
      this->current_offset = start = RTC_NORMAL_REGION_WORDS;
      in_normal = false;
    }
    if (start + total_words > PREF_TOTAL_WORDS)
      return {};  // Doesn't fit in RTC memory
    // Convert preference offset to RTC memory offset
    offset = static_cast<uint16_t>(in_normal ? start + RTC_EBOOT_REGION_WORDS : start - RTC_NORMAL_REGION_WORDS);
    this->current_offset = start + total_words;
  }

  auto *pref = new ESP8266PreferenceBackend();  // NOLINT(cppcoreguidelines-owning-memory)
  pref->offset = offset;
  pref->type = type;
  pref->length_words = static_cast<uint8_t>(length_words);
  pref->in_flash = in_flash;
  return ESPPreferenceObject(pref);
}

bool ESP8266Preferences::sync() {
  if (!s_flash_dirty)
    return true;
  if (s_prevent_write)
    return false;

  ESP_LOGD(TAG, "Saving");
  // Interrupts stay enabled: masking them for a whole sector erase drains the WiFi SDK heap
  SpiFlashOpResult erase_res = spi_flash_erase_sector(get_esp8266_flash_sector());
  SpiFlashOpResult write_res = SPI_FLASH_RESULT_OK;
  if (erase_res == SPI_FLASH_RESULT_OK) {
    write_res = spi_flash_write(get_esp8266_flash_address(), s_flash_storage, ESP8266_FLASH_STORAGE_SIZE * 4);
  }
  if (erase_res != SPI_FLASH_RESULT_OK) {
    ESP_LOGE(TAG, "Erasing failed");
    return false;
  }
  if (write_res != SPI_FLASH_RESULT_OK) {
    ESP_LOGE(TAG, "Writing failed");
    return false;
  }

  s_flash_dirty = false;
  return true;
}

bool ESP8266Preferences::reset() {
  ESP_LOGD(TAG, "Erasing storage");
  SpiFlashOpResult erase_res = spi_flash_erase_sector(get_esp8266_flash_sector());
  if (erase_res != SPI_FLASH_RESULT_OK) {
    ESP_LOGE(TAG, "Erasing failed");
    return false;
  }

  // Protect flash from writing till restart
  s_prevent_write = true;
  return true;
}

static ESP8266Preferences s_preferences;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

// RTC memory does not survive a power loss
bool ESP8266PreferenceBackend::sync() { return this->in_flash && get_preferences()->sync(); }

ESP8266Preferences *get_preferences() { return &s_preferences; }

void setup_preferences() {
  s_preferences.setup();
  global_preferences = &s_preferences;
}
void preferences_prevent_write(bool prevent) { s_prevent_write = prevent; }

}  // namespace esphome::esp8266

namespace esphome {
ESPPreferences *global_preferences;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
}  // namespace esphome

#endif  // USE_ESP8266
