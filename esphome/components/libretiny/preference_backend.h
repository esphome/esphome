#pragma once
#ifdef USE_LIBRETINY

#include "esphome/core/defines.h"

#include <cstddef>
#include <cstdint>

namespace esphome::libretiny {

enum class PreferenceStorage : uint8_t {
  PREFERENCE_STORAGE_NONE,  // default-constructed: refuses every operation
  PREFERENCE_STORAGE_FLASH,
  // storage: rtc lives under its own FlashDB name prefix, so the database can drop every rtc entry
  // at once after a boot that RTC memory would not have survived
  PREFERENCE_STORAGE_RTC,
};

// Reads and writes go through the one FlashDB database in LibreTinyPreferences.
class LibreTinyPreferenceBackend final {
 public:
  bool save(const uint8_t *data, size_t len);
  bool load(uint8_t *data, size_t len);
  bool sync();
  bool is_valid() const { return this->storage != PreferenceStorage::PREFERENCE_STORAGE_NONE; }
#ifdef USE_LIBRETINY_RTC_PREFERENCES
  bool is_rtc() const { return this->storage == PreferenceStorage::PREFERENCE_STORAGE_RTC; }
#else
  static constexpr bool is_rtc() { return false; }
#endif

  uint32_t key{0};
  // A backend built by hand must set this; NONE refuses every operation
  PreferenceStorage storage{PreferenceStorage::PREFERENCE_STORAGE_NONE};
};

class LibreTinyPreferences;
LibreTinyPreferences *get_preferences();

}  // namespace esphome::libretiny

namespace esphome {
using PreferenceBackend = libretiny::LibreTinyPreferenceBackend;
}  // namespace esphome

#endif  // USE_LIBRETINY
