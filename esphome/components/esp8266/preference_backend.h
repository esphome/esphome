#pragma once
#ifdef USE_ESP8266

#include <cstddef>
#include <cstdint>

namespace esphome::esp8266 {

enum class PreferenceStorage : uint8_t {
  PREFERENCE_STORAGE_NONE,  // default-constructed: refuses every operation
  PREFERENCE_STORAGE_RTC,
  PREFERENCE_STORAGE_FLASH,
};

class ESP8266PreferenceBackend final {
 public:
  bool save(const uint8_t *data, size_t len);
  bool load(uint8_t *data, size_t len);
  bool sync();
  bool is_valid() const { return this->storage != PreferenceStorage::PREFERENCE_STORAGE_NONE; }
  bool is_flash() const { return this->storage == PreferenceStorage::PREFERENCE_STORAGE_FLASH; }

  uint32_t type = 0;
  uint16_t offset = 0;
  uint8_t length_words = 0;  // Max 255 words (1020 bytes of data)
  // A backend built by hand must set this; NONE refuses every operation
  PreferenceStorage storage = PreferenceStorage::PREFERENCE_STORAGE_NONE;
};

class ESP8266Preferences;
ESP8266Preferences *get_preferences();

}  // namespace esphome::esp8266

namespace esphome {
using PreferenceBackend = esp8266::ESP8266PreferenceBackend;
}  // namespace esphome

#endif  // USE_ESP8266
