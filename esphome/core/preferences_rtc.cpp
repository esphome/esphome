#include "esphome/core/defines.h"
#ifdef USE_PREFERENCE_SLOT_SEARCH
#include "esphome/core/preferences_rtc.h"
#include "esphome/core/log.h"

namespace esphome {

ESPHOME_LOG_TAG(TAG, "preferences");

const uint8_t *rtc_pref_snapshot(bool take, size_t size_words, void (*fill)(uint32_t *words)) {
  if (take && rtc_pref_snapshot_words() == nullptr && !App.is_setup_complete()) {
    uint32_t *words = RAMAllocator<uint32_t>().allocate(size_words);
    if (words == nullptr) {
      ESP_LOGW(TAG, "No memory to copy the storage");
    } else {
      fill(words);
      rtc_pref_state |= reinterpret_cast<uintptr_t>(words);
    }
  }
  return reinterpret_cast<const uint8_t *>(rtc_pref_snapshot_words());
}

void rtc_pref_release_snapshot() {
  RAMAllocator<uint32_t>().deallocate(rtc_pref_snapshot_words(), 0);
  rtc_pref_state &= 1;
}

void rtc_pref_log_no_room(size_t length) { ESP_LOGE(TAG, "Storage full, a value of %zu bytes is not saved", length); }

}  // namespace esphome

#endif  // USE_PREFERENCE_SLOT_SEARCH
