#ifdef USE_LIBRETINY

#include "preferences.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include <cstddef>
#include <cstring>
#include <span>

namespace esphome::libretiny {

ESPHOME_LOG_TAG(TAG, "preferences");

// A saved value. It stays after sync() writes it, for the next save(), until a sync() finds it was not saved again.
struct NVSData {
  NVSData *next;
  uint32_t key;
  uint16_t len;
  bool pending;  // Not written to flash yet
#ifdef USE_LIBRETINY_RTC_PREFERENCES
  bool rtc;
  bool is_rtc() const { return this->rtc; }
#else
  static constexpr bool is_rtc() { return false; }
#endif
  uint8_t data[];
};

static NVSData *s_saves{nullptr};  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

// Returns the link that points at the entry for key, or the null link at the end of the list.
// A flash and an rtc entry may share a key.
static NVSData **find_save(uint32_t key, bool rtc) {
  NVSData **link = &s_saves;
  while (*link != nullptr && ((*link)->key != key || (*link)->is_rtc() != rtc))
    link = &(*link)->next;
  return link;
}

static void remove_save(NVSData **link) {
  NVSData *save = *link;
  *link = save->next;
  RAMAllocator<NVSData>().deallocate(save, 1);
}

static void clear_saves() {
  while (s_saves != nullptr)
    remove_save(&s_saves);
}

// The FlashDB name of a key: its decimal digits, with a prefix for storage: rtc so one pass over the
// database finds every rtc entry. Without rtc storage is_rtc() is a constant false and the branch folds away.
static constexpr size_t KEY_NAME_SIZE = UINT32_MAX_STR_SIZE + 1;
static constexpr char RTC_KEY_PREFIX = 'r';
static void key_name(char (&buf)[KEY_NAME_SIZE], uint32_t key, bool rtc) {
  char *digits = buf;
  if (rtc)
    *digits++ = RTC_KEY_PREFIX;
  uint32_to_str(std::span<char, UINT32_MAX_STR_SIZE>(digits, UINT32_MAX_STR_SIZE), key);
}

#ifdef USE_LIBRETINY_RTC_PREFERENCES
// Whether this boot followed a reset that RTC memory survives on ESP32 and ESP8266. LibreTiny chips
// have no such memory, so storage: rtc keeps preferences in flash and uses this to forget them.
static bool boot_kept_rtc_preferences() {
  switch (lt_get_reboot_reason()) {
    case REBOOT_REASON_SOFTWARE:
    case REBOOT_REASON_WATCHDOG:
    case REBOOT_REASON_CRASH:
    case REBOOT_REASON_SLEEP_GPIO:
    case REBOOT_REASON_SLEEP_RTC:
    case REBOOT_REASON_SLEEP_USB:
      return true;
    default:  // power-on, brown-out, reset pin, debugger, unknown
      return false;
  }
}
#endif  // USE_LIBRETINY_RTC_PREFERENCES

bool LibreTinyPreferenceBackend::save(const uint8_t *data, size_t len) {
  if (!this->is_valid() || len > UINT16_MAX)
    return false;
  NVSData **link = find_save(this->key, this->is_rtc());
  NVSData *save = *link;
  if (save == nullptr || save->len != len) {
    // A failure keeps the value that is already waiting
    save = RAMAllocator<NVSData>().reallocate(save, 1, offsetof(NVSData, data) + len);
    if (save == nullptr) {
      ESP_LOGE(TAG, "No memory to save key %" PRIu32 ", length=%zu", this->key, len);
      return false;
    }
    if (*link == nullptr) {
      save->next = nullptr;  // An entry that was resized keeps its place in the list
#ifdef USE_LIBRETINY_RTC_PREFERENCES
      save->rtc = this->is_rtc();
#endif
    }
    *link = save;
    save->key = this->key;
    save->len = len;
  }
  memcpy(save->data, data, len);
  save->pending = true;
  ESP_LOGVV(TAG, "save: key: %" PRIu32 ", len: %zu", this->key, len);
  return true;
}

bool LibreTinyPreferenceBackend::load(uint8_t *data, size_t len) {
  if (!this->is_valid())
    return false;
  // A value in the list is at least as new as the stored one
  if (const NVSData *save = *find_save(this->key, this->is_rtc()); save != nullptr) {
    if (save->len != len)
      return false;
    memcpy(data, save->data, len);
    return true;
  }

  char key_str[KEY_NAME_SIZE];
  key_name(key_str, this->key, this->is_rtc());
  LibreTinyPreferences *prefs = get_preferences();
  fdb_blob_make(&prefs->blob, data, len);
  size_t actual_len = fdb_kv_get_blob(&prefs->db, key_str, &prefs->blob);
  if (actual_len != len) {
    ESP_LOGVV(TAG, "NVS length does not match (%zu!=%zu)", actual_len, len);
    return false;
  } else {
    ESP_LOGVV(TAG, "fdb_kv_get_blob: key: %s, len: %zu", key_str, len);
  }
  return true;
}

void LibreTinyPreferences::open() {
  //
  fdb_err_t err = fdb_kvdb_init(&this->db, "esphome", "kvs", NULL, NULL);
  if (err != FDB_NO_ERR) {
    LT_E("fdb_kvdb_init(...) failed: %d", err);
    return;
  }
  LT_I("Preferences initialized");
#ifdef USE_LIBRETINY_RTC_PREFERENCES
  if (!boot_kept_rtc_preferences())
    this->discard_rtc_entries_();
#endif
}

#ifdef USE_LIBRETINY_RTC_PREFERENCES
ESPPreferenceObject LibreTinyPreferences::make_preference(size_t length, uint32_t type, bool in_flash) {
  return ESPPreferenceObject(this->make_backend_(type, !in_flash));
}

// One pass over the database deletes every rtc entry. FlashDB only marks a deleted entry's status in place
// and its iterator steps by address, so deleting the current entry is safe. This runs before the logger
// exists, so it logs through LibreTiny; a failed delete is a flash fault the next write will report as well.
void LibreTinyPreferences::discard_rtc_entries_() {
  uint16_t discarded = 0;
  fdb_kv_iterator iterator;
  fdb_kv_iterator_init(&iterator);
  while (fdb_kv_iterate(&this->db, &iterator)) {
    const char *name = iterator.curr_kv.name;
    if (name[0] != RTC_KEY_PREFIX)
      continue;
    if (const fdb_err_t err = fdb_kv_del(&this->db, name); err != FDB_NO_ERR) {
      LT_E("Failed to discard rtc preference %s: %d", name, err);
      continue;
    }
    discarded++;
  }
  if (discarded != 0) {
    LT_D("Discarded %u rtc preferences after a hard reset", discarded);
  }
}
#endif

ESPPreferenceObject LibreTinyPreferences::make_preference(size_t length, uint32_t type) {
  return ESPPreferenceObject(this->make_backend_(type));
}

LibreTinyPreferenceBackend LibreTinyPreferences::make_backend_(uint32_t type, bool rtc) {
  LibreTinyPreferenceBackend backend;
  backend.key = type;
  backend.storage = rtc ? PreferenceStorage::PREFERENCE_STORAGE_RTC : PreferenceStorage::PREFERENCE_STORAGE_FLASH;
  return backend;
}

bool LibreTinyPreferences::load_from_key(uint32_t type, uint8_t *data, size_t len) {
  LibreTinyPreferenceBackend backend = this->make_backend_(type);
  return backend.load(data, len);
}

bool LibreTinyPreferences::sync() {
  if (s_saves == nullptr)
    return true;
  // No database after reset() or a failed open, both already logged. FlashDB sets init_ok only when the open
  // succeeds and clears it in fdb_kvdb_deinit().
  if (!this->db.parent.init_ok) {
    clear_saves();
    return false;
  }

  int cached = 0, written = 0, failed = 0;
  fdb_err_t last_err = FDB_NO_ERR;
  uint32_t last_key = 0;

  for (NVSData **link = &s_saves; *link != nullptr;) {
    NVSData *save = *link;
    if (!save->pending) {
      remove_save(link);
      continue;
    }
    const size_t len = save->len;
    char key_str[KEY_NAME_SIZE];
    key_name(key_str, save->key, save->is_rtc());
    ESP_LOGVV(TAG, "Checking if FDB data %s has changed", key_str);
    if (this->is_changed_(&this->db, *save, key_str)) {
      ESP_LOGV(TAG, "sync: key: %s, len: %zu", key_str, len);
      fdb_blob_make(&this->blob, save->data, len);
      fdb_err_t err = fdb_kv_set_blob(&this->db, key_str, &this->blob);
      if (err != FDB_NO_ERR) {
        ESP_LOGV(TAG, "fdb_kv_set_blob('%s', len=%zu) failed: %d", key_str, len, err);
        failed++;
        last_err = err;
        last_key = save->key;
      } else {
        written++;
      }
    } else {
      ESP_LOGV(TAG, "FDB data not changed; skipping %" PRIu32 "  len=%zu", save->key, len);
      cached++;
    }
    save->pending = false;
    link = &save->next;
  }
  if (s_saves == nullptr)
    return true;  // Nothing was waiting, only old entries were freed

  if (failed > 0) {
    ESP_LOGE(TAG, "Writing %d items: %d cached, %d written, %d failed. Last error=%d for key=%" PRIu32,
             cached + written + failed, cached, written, failed, last_err, last_key);
  } else if (written > 0) {
    ESP_LOGD(TAG, "Writing %d items: %d cached, %d written, %d failed", cached + written + failed, cached, written,
             failed);
  } else {
    ESP_LOGV(TAG, "Writing %d items: %d cached, %d written, %d failed", cached + written + failed, cached, written,
             failed);
  }

  return failed == 0;
}

bool LibreTinyPreferences::is_changed_(fdb_kvdb_t db, const NVSData &to_save, const char *key_str) {
  struct fdb_kv kv;
  fdb_kv_t kvp = fdb_kv_get_obj(db, key_str, &kv);
  if (kvp == nullptr) {
    ESP_LOGV(TAG, "fdb_kv_get_obj('%s'): nullptr - the key might not be set yet", key_str);
    return true;
  }

  // Check size first - if different, data has changed
  if (kv.value_len != to_save.len) {
    return true;
  }

  // Most preferences are small, use stack buffer with heap fallback for large ones
  SmallBufferWithHeapFallback<256> stored_data(kv.value_len);
  fdb_blob_make(&this->blob, stored_data.get(), kv.value_len);
  size_t actual_len = fdb_kv_get_blob(db, key_str, &this->blob);
  if (actual_len != kv.value_len) {
    ESP_LOGV(TAG, "fdb_kv_get_blob('%s') len mismatch: %zu != %zu", key_str, actual_len, (size_t) kv.value_len);
    return true;
  }

  // Compare the actual data. fdb_kv_get_blob filled stored_data through this->blob, which the analyzer cannot see.
  // NOLINTNEXTLINE(clang-analyzer-unix.cstring.UninitializedRead)
  return memcmp(to_save.data, stored_data.get(), kv.value_len) != 0;
}

bool LibreTinyPreferences::reset() {
  ESP_LOGD(TAG, "Erasing storage");
  clear_saves();

  fdb_kv_set_default(&this->db);
  fdb_kvdb_deinit(&this->db);
  return true;
}

static LibreTinyPreferences s_preferences;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

// An RTC entry is discarded on a power-on boot
bool LibreTinyPreferenceBackend::sync() {
  return this->storage == PreferenceStorage::PREFERENCE_STORAGE_FLASH && get_preferences()->sync();
}

LibreTinyPreferences *get_preferences() { return &s_preferences; }

void setup_preferences() {
  s_preferences.open();
  global_preferences = &s_preferences;
}

}  // namespace esphome::libretiny

namespace esphome {
ESPPreferences *global_preferences;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
}  // namespace esphome

#endif  // USE_LIBRETINY
