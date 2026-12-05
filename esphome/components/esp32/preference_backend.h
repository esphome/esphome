#pragma once
#ifdef USE_ESP32

#include <cstddef>
#include <cstdint>

namespace esphome::esp32 {

enum class PreferenceStorage : uint8_t {
  PREFERENCE_STORAGE_NONE,  // default-constructed: refuses every operation
  PREFERENCE_STORAGE_NVS,
  PREFERENCE_STORAGE_RTC,
};

class ESP32PreferenceBackend final {
 public:
  bool save(const uint8_t *data, size_t len);
  bool load(uint8_t *data, size_t len);
  bool sync();
  bool is_valid() const { return this->storage != PreferenceStorage::PREFERENCE_STORAGE_NONE; }

  uint32_t key{0};
  uint16_t rtc_offset{0};   // RTC path: word offset into the RTC storage region
  uint8_t length_words{0};  // RTC path: data length in 32-bit words
  // A backend built by hand must set this; NONE refuses every operation
  PreferenceStorage storage{PreferenceStorage::PREFERENCE_STORAGE_NONE};
};

class ESP32Preferences;
ESP32Preferences *get_preferences();

}  // namespace esphome::esp32

namespace esphome {
using PreferenceBackend = esp32::ESP32PreferenceBackend;
}  // namespace esphome

#endif  // USE_ESP32
