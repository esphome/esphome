#ifdef USE_ESP32

#include "preferences.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/preferences_rtc.h"
#include <esp_attr.h>
#include <esp_idf_version.h>
#include <nvs_flash.h>
#include <soc/soc_caps.h>
#include <algorithm>
#include <cstring>
#include <vector>

namespace esphome::esp32 {

ESPHOME_LOG_TAG(TAG, "preferences");

struct NVSData {
  uint32_t key;
  SmallInlineBuffer<8> data;  // Most prefs fit in 8 bytes (covers fan, cover, select, etc.)
};

// The NVS namespace for ESPHome's preferences.
static constexpr const char ESPHOME_NAMESPACE[] = "esphome";

// Key that stores the preferences metadata.
static constexpr const char METADATA_KEY[] = "metadata";

// The original preferences format.
// All values are stored in NVS as blobs.
static constexpr uint8_t FORMAT_V1 = 1;

// Values of up to 7 bytes are stored as an i64 with the length in the top byte, 8-byte values as a u64 and larger
// values as blobs, all under the same key name. Values still held as V1 blobs are read until they are next written.
// Writing a key with another type replaces the old entry, so a value has one entry.
static constexpr uint8_t FORMAT_V2 = 2;

// The most recently supported format.
// Preferences will be erased on a downgrade when the stored format version is greater than this value.
static constexpr uint8_t FORMAT_LATEST_SUPPORTED = FORMAT_V2;

// The format new and converted preferences use. NVS replaces an integer with a blob only from ESP-IDF 5.5, and its
// legacy duplicate key mode never replaces another type, so those builds stay on V1.
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 5, 0) && !defined(CONFIG_NVS_LEGACY_DUP_KEYS_COMPATIBILITY)
static constexpr uint8_t FORMAT_ADOPTED = FORMAT_V2;
#else
static constexpr uint8_t FORMAT_ADOPTED = FORMAT_V1;
#endif

union Metadata {
  struct {
    uint8_t format;
    uint8_t reserved[7];
  };
  uint64_t raw;
};

static constexpr size_t KEY_NAME_MAX_SIZE = UINT32_MAX_STR_SIZE;
static_assert(KEY_NAME_MAX_SIZE <= NVS_KEY_NAME_MAX_SIZE);

// Bit position of the length byte in a value stored as an i64; the length keeps the sign bit clear.
static constexpr unsigned I64_LENGTH_SHIFT = 56;

// The preference format, zero when preferences are not initialized.
static uint8_t s_format{0};  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

static bool stored_as_integer(size_t len) { return s_format >= FORMAT_V2 && len <= sizeof(uint64_t); }

static esp_err_t nvs_read_blob(uint32_t handle, const char *key_name, uint8_t *out, size_t len) {
  size_t current_len;
  const esp_err_t err = nvs_get_blob(handle, key_name, nullptr, &current_len);
  if (err != ESP_OK)
    return err;
  if (current_len != len)
    return ESP_ERR_NVS_INVALID_LENGTH;
  return out == nullptr ? ESP_OK : nvs_get_blob(handle, key_name, out, &current_len);
}

// Fills key_name and reads exactly len bytes into out; with out null, only checks that a value of that length is
// stored. A value not yet rewritten in the integer form is read from its blob.
static esp_err_t nvs_read_value(uint32_t handle, uint32_t key, char *key_name, uint8_t *out, size_t len) {
  *uint32_to_str_unchecked(key_name, key) = '\0';
  if (stored_as_integer(len)) {
    uint64_t value = 0;
    esp_err_t err;
    if (len == sizeof(uint64_t)) {
      err = nvs_get_u64(handle, key_name, &value);
    } else {
      int64_t stored = 0;
      err = nvs_get_i64(handle, key_name, &stored);
      value = static_cast<uint64_t>(stored);
      if (err == ESP_OK && (value >> I64_LENGTH_SHIFT) != len)
        return ESP_ERR_NVS_INVALID_LENGTH;
    }
    if (err == ESP_OK) {
      if (out != nullptr)
        memcpy(out, &value, len);
      return ESP_OK;
    }
    if (err != ESP_ERR_NVS_NOT_FOUND && err != ESP_ERR_NVS_TYPE_MISMATCH)
      return err;
  }
  return nvs_read_blob(handle, key_name, out, len);
}

static std::vector<NVSData> s_pending_save;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

// RTC memory backend for preferences requested with in_flash=false. Survives deep sleep and
// software/CPU resets, but not power loss; integrity is guarded by a per-record checksum so
// power-on garbage is detected on load. Keep this small: RTC memory is scarce and shared.
//
// Only compiled in when USE_ESP32_RTC_PREFERENCES_STORAGE is set (see preferences.h): the storage
// buffer reserves RTC memory, so it exists only when some config option actually selected RTC
// storage AND the variant has RTC memory (the ESP32-C2 and -C61 have none, so RTC_NOINIT_ATTR would
// have no section to land in and fail to link). Otherwise in_flash=false transparently falls back
// to NVS (see make_preference below).
//
// On variants with only RTC fast memory (C3/C6/H2/P4/C5/...) RTC_NOINIT_ATTR lands in RTC fast memory.
// This is still safe: the linker reserves .rtc_noinit ahead of any RTC-fast-as-heap pool
// (CONFIG_ESP_SYSTEM_ALLOW_RTC_FAST_MEM_AS_HEAP), and IDF keeps the RTC fast power domain on in deep
// sleep (forced on whether or not it is used as heap), so the data is retained across both resets and
// deep sleep -- only power loss clears it.
#ifdef USE_ESP32_RTC_PREFERENCES_STORAGE
static constexpr size_t RTC_PREF_SIZE_WORDS = 64;  // 256 bytes
static constexpr size_t RTC_PREF_MAX_WORDS = 255;  // length_words field is a uint8_t

// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
static RTC_NOINIT_ATTR uint32_t s_rtc_storage[RTC_PREF_SIZE_WORDS];
static uint8_t *rtc_bytes() { return reinterpret_cast<uint8_t *>(s_rtc_storage); }

static bool save_to_rtc(uint16_t offset, uint32_t key, uint8_t length_words, const uint8_t *data, size_t len) {
  if (rtc_pref_bytes_to_words(len) != length_words)
    return false;
  const size_t buffer_size = static_cast<size_t>(length_words) + 1;
  if (static_cast<size_t>(offset) + buffer_size > RTC_PREF_SIZE_WORDS)
    return false;
  rtc_pref_encode_record(rtc_bytes() + offset * 4u, rtc_pref_seed(key, len), length_words * 4u, data, len);
  return true;
}

static bool load_from_rtc(uint16_t offset, uint32_t key, uint8_t length_words, uint8_t *data, size_t len) {
  if (rtc_pref_bytes_to_words(len) != length_words)
    return false;
  const size_t buffer_size = static_cast<size_t>(length_words) + 1;
  if (static_cast<size_t>(offset) + buffer_size > RTC_PREF_SIZE_WORDS)
    return false;
  const uint8_t *record = rtc_bytes() + offset * 4u;
  const size_t size = length_words * 4u;
  const uint32_t seed = rtc_pref_seed(key, len);
  if (rtc_pref_decode_record(record, seed, size, data, len))
    return true;
  // Look where the previous firmware left it. RTC memory holds garbage after a power-on or brownout, and a deep
  // sleep wake runs the same firmware.
  const esp_reset_reason_t reason = esp_reset_reason();
  if (reason != ESP_RST_POWERON && reason != ESP_RST_BROWNOUT && reason != ESP_RST_DEEPSLEEP) {
    const uint8_t *old = rtc_pref_snapshot(RTC_PREF_SIZE_WORDS, [](uint32_t *words) {
      memcpy(words, s_rtc_storage, sizeof(s_rtc_storage));
      return true;
    });
    if (old != nullptr &&
        rtc_pref_find_and_move(old, sizeof(s_rtc_storage), 4, offset * 4u, seed, size, data, len,
                               rtc_pref_memory_reader(s_rtc_storage), [](size_t at, const uint8_t *src, size_t n) {
                                 memcpy(rtc_bytes() + at, src, n);
                                 return true;
                               }))
      return true;
  }
  // Firmware before 2027.1.0 left the length out of the check; remove in 2027.7.0
  return rtc_pref_decode_record(record, key, size, data, len) &&
         (rtc_pref_safe_mode || save_to_rtc(offset, key, length_words, data, len));
}

void ESP32Preferences::setup_complete() { rtc_pref_release_snapshot(); }
#endif  // USE_ESP32_RTC_PREFERENCES_STORAGE

// open() runs from app_main() before the logger is initialized, so any failure
// must be deferred until after global_logger is set. This is emitted from the
// first make_preference() call, which runs from the generated setup() after
// log->pre_setup() has run at EARLY_INIT priority.
static esp_err_t s_open_err = ESP_OK;    // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static bool s_partition_erased = false;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

bool ESP32PreferenceBackend::save(const uint8_t *data, size_t len) {
#ifdef USE_ESP32_RTC_PREFERENCES_STORAGE
  if (!this->in_flash)
    return save_to_rtc(this->rtc_offset, this->key, this->length_words, data, len);
#endif
  // try find in pending saves and update that
  for (auto &obj : s_pending_save) {
    if (obj.key == this->key) {
      obj.data.set(data, len);
      return true;
    }
  }
  NVSData save{};
  save.key = this->key;
  save.data.set(data, len);
  s_pending_save.push_back(std::move(save));
  ESP_LOGVV(TAG, "s_pending_save: key: %" PRIu32 ", len: %zu", this->key, len);
  return true;
}

bool ESP32PreferenceBackend::sync() {
#ifdef USE_ESP32_RTC_PREFERENCES_STORAGE
  if (!this->in_flash)
    return false;  // RTC memory does not survive a power loss
#endif
  return get_preferences()->sync_key(this->key);
}

bool ESP32PreferenceBackend::load(uint8_t *data, size_t len) {
#ifdef USE_ESP32_RTC_PREFERENCES_STORAGE
  if (!this->in_flash)
    return load_from_rtc(this->rtc_offset, this->key, this->length_words, data, len);
#endif
  // try find in pending saves and load from that
  for (auto &obj : s_pending_save) {
    if (obj.key == this->key) {
      if (obj.data.size() != len) {
        // size mismatch
        return false;
      }
      memcpy(data, obj.data.data(), len);
      return true;
    }
  }

  char key_name[KEY_NAME_MAX_SIZE];
  const esp_err_t err = nvs_read_value(this->nvs_handle, this->key, key_name, data, len);
  if (err == ESP_OK) {
    ESP_LOGVV(TAG, "NVS read '%s': length=%zu", key_name, len);
    return true;
  }
  ESP_LOGV(TAG, "NVS read '%s': %s", key_name, esp_err_to_name(err));
  return false;
}

void ESP32Preferences::open() {
  // Runs from app_main() before the logger is initialized; any logging here
  // must be deferred. See s_open_err and make_preference() below.
  // Components that need NVS check nvs_handle instead of initializing it again.
  nvs_flash_init();

  Metadata metadata{};
  bool adopt_latest_format = false;
  this->nvs_handle = 0;
  esp_err_t err = nvs_open(ESPHOME_NAMESPACE, NVS_READWRITE, &this->nvs_handle);
  if (err == ESP_OK) {
    err = nvs_get_u64(this->nvs_handle, METADATA_KEY, &metadata.raw);
    if (err == ESP_OK) {
      if (metadata.format < FORMAT_V1 || metadata.format > FORMAT_LATEST_SUPPORTED) {
        err = ESP_ERR_NOT_SUPPORTED;
      }
    } else if (err == ESP_ERR_NVS_NOT_FOUND) {
      // New or V1 preferences: V2 still reads the V1 blobs and converts each value when it next changes
      adopt_latest_format = true;
      err = ESP_OK;
    } else if (err != ESP_ERR_NVS_TYPE_MISMATCH) {
      // A read error says nothing about the stored data: leave it alone and run this boot without preferences
      s_open_err = err;
      nvs_close(this->nvs_handle);
      this->nvs_handle = 0;
      return;
    }
    if (err != ESP_OK) {
      // Try to resolve the error by erasing just the ESPHome namespace within NVS.
      s_open_err = err;
      err = nvs_erase_all(this->nvs_handle);
      adopt_latest_format = true;
    }
  } else {
    s_open_err = err;
  }
  if (err != ESP_OK) {
    // For unrecoverable errors, erase the entire NVS partition including other namespaces.
    s_partition_erased = true;
    nvs_close(this->nvs_handle);
    this->nvs_handle = 0;
    nvs_flash_deinit();
    nvs_flash_erase();
    nvs_flash_init();
    err = nvs_open(ESPHOME_NAMESPACE, NVS_READWRITE, &this->nvs_handle);
    if (err != ESP_OK)
      return;
    adopt_latest_format = true;
  }
  if (adopt_latest_format) {
    metadata.format = FORMAT_ADOPTED;
    // A full partition can refuse the metadata: keep the original format, which needs none
    if (FORMAT_ADOPTED != FORMAT_V1 && nvs_set_u64(this->nvs_handle, METADATA_KEY, metadata.raw) != ESP_OK)
      metadata.format = FORMAT_V1;
  }
  s_format = metadata.format;
}

ESPPreferenceObject ESP32Preferences::make_preference(size_t length, uint32_t type, bool in_flash) {
#ifdef USE_ESP32_RTC_PREFERENCES_STORAGE
  if (!in_flash)
    return this->make_rtc_preference_(length, type);
#else
  if (!in_flash) {
    // RTC storage is not compiled in (no config option selected it), so this request
    // falls back to NVS -- the historic ESP32 behavior. Warn once so callers explicitly
    // asking for RTC storage can discover the fallback.
    static bool warned = false;
    if (!warned) {
      ESP_LOGW(TAG, "RTC preference storage not compiled in; using NVS (enable with 'preferences: rtc_storage: true')");
      warned = true;
    }
  }
#endif
  // in_flash, or RTC storage not compiled in: fall back to NVS.
  return this->make_preference(length, type);
}

ESPPreferenceObject ESP32Preferences::make_preference(size_t length, uint32_t type) {
  if (s_open_err != ESP_OK) {
    const LogString *outcome = this->nvs_handle == 0 ? LOG_STR("NVS unavailable")
                               : s_partition_erased  ? LOG_STR("erased the whole NVS partition")
                                                     : LOG_STR("erased the stored preferences");
    ESP_LOGW(TAG, "Open failed: %s - %s", esp_err_to_name(s_open_err), LOG_STR_ARG(outcome));
    s_open_err = ESP_OK;
  }
  // NOLINTNEXTLINE(cppcoreguidelines-owning-memory)
  return ESPPreferenceObject(new ESP32PreferenceBackend(this->make_backend_(type)));
}

ESP32PreferenceBackend ESP32Preferences::make_backend_(uint32_t type) const {
  // in_flash keeps its default of true, selecting the NVS path
  ESP32PreferenceBackend backend;
  backend.nvs_handle = this->nvs_handle;
  backend.key = type;
  return backend;
}

bool ESP32Preferences::load_from_key(uint32_t type, uint8_t *data, size_t len) {
  ESP32PreferenceBackend backend = this->make_backend_(type);
  return backend.load(data, len);
}

#ifdef USE_ESP32_RTC_PREFERENCES_STORAGE
ESPPreferenceObject ESP32Preferences::make_rtc_preference_(size_t length, uint32_t type) {
  const uint32_t length_words = rtc_pref_bytes_to_words(length);
  if (length_words > RTC_PREF_MAX_WORDS) {
    ESP_LOGE(TAG, "RTC preference too large: %" PRIu32 " words", length_words);
    return {};
  }
  const uint32_t total_words = length_words + 1;  // +1 for checksum
  if (static_cast<size_t>(this->current_rtc_offset_) + total_words > RTC_PREF_SIZE_WORDS) {
    ESP_LOGE(TAG, "RTC preference storage full, cannot allocate %" PRIu32 " words", total_words);
    return {};
  }
  auto *pref = new ESP32PreferenceBackend();  // NOLINT(cppcoreguidelines-owning-memory)
  pref->key = type;
  pref->in_flash = false;
  pref->rtc_offset = this->current_rtc_offset_;
  pref->length_words = static_cast<uint8_t>(length_words);
  this->current_rtc_offset_ += static_cast<uint16_t>(total_words);

  return ESPPreferenceObject(pref);
}
#endif  // USE_ESP32_RTC_PREFERENCES_STORAGE

bool ESP32Preferences::sync() {
  if (s_pending_save.empty())
    return true;
  // No handle after reset() or a failed open, both already logged
  if (this->nvs_handle == 0) {
    s_pending_save.clear();
    return false;
  }

  ESP_LOGV(TAG, "Saving %zu items...", s_pending_save.size());
  int cached = 0, written = 0, failed = 0;
  esp_err_t last_err = ESP_OK;
  uint32_t last_key = 0;

  for (const auto &save : s_pending_save) {
    bool changed;
    esp_err_t err = this->write_if_changed_(save, &changed);
    if (err != ESP_OK) {
      failed++;
      last_err = err;
      last_key = save.key;
    } else if (changed) {
      written++;
    } else {
      cached++;
    }
  }
  s_pending_save.clear();

  if (failed > 0) {
    ESP_LOGE(TAG, "Writing %d items: %d cached, %d written, %d failed. Last error=%s for key=%" PRIu32,
             cached + written + failed, cached, written, failed, esp_err_to_name(last_err), last_key);
  } else if (written > 0) {
    ESP_LOGD(TAG, "Writing %d items: %d cached, %d written, %d failed", cached + written + failed, cached, written,
             failed);
  } else {
    ESP_LOGV(TAG, "Writing %d items: %d cached, %d written, %d failed", cached + written + failed, cached, written,
             failed);
  }

  // note: commit on esp-idf currently is a no-op, nvs_set_blob always writes
  esp_err_t err = nvs_commit(this->nvs_handle);
  if (err != 0) {
    ESP_LOGV(TAG, "nvs_commit() failed: %s", esp_err_to_name(err));
    return false;
  }

  return failed == 0;
}

esp_err_t ESP32Preferences::write_if_changed_(const NVSData &save, bool *changed) {
  const uint32_t key = save.key;
  const uint8_t *const data = save.data.data();
  const size_t len = save.data.size();
  *changed = false;
  char key_name[KEY_NAME_MAX_SIZE];
  // Only a stored value of the same length can be unchanged, so the comparison buffer is not allocated otherwise
  esp_err_t err = nvs_read_value(this->nvs_handle, key, key_name, nullptr, len);
  if (err == ESP_OK) {
    SmallBufferWithHeapFallback<256> current(len);
    err = nvs_read_value(this->nvs_handle, key, key_name, current.get(), len);
    if (err == ESP_OK && memcmp(data, current.get(), len) == 0) {
      ESP_LOGV(TAG, "NVS unchanged: key=%" PRIu32 ", length=%zu", key, len);
      return ESP_OK;
    }
  }
  ESP_LOGVV(TAG, "NVS read '%s': %s", key_name, esp_err_to_name(err));
  // A V1 blob under this key is replaced by the integer entry
  if (stored_as_integer(len)) {
    uint64_t value = 0;
    memcpy(&value, data, len);
    if (len == sizeof(uint64_t)) {
      err = nvs_set_u64(this->nvs_handle, key_name, value);
    } else {
      value |= static_cast<uint64_t>(len) << I64_LENGTH_SHIFT;
      err = nvs_set_i64(this->nvs_handle, key_name, static_cast<int64_t>(value));
    }
    ESP_LOGVV(TAG, "NVS set '%s': %s, value=0x%" PRIx64, key_name, esp_err_to_name(err), value);
  } else {
    err = nvs_set_blob(this->nvs_handle, key_name, data, len);
    ESP_LOGVV(TAG, "NVS set '%s': %s, length=%zu", key_name, esp_err_to_name(err), len);
  }
  if (err == ESP_OK) {
    *changed = true;
    ESP_LOGV(TAG, "NVS changed: key=%" PRIu32 ", length=%zu", key, len);
  }
  return err;
}

bool ESP32Preferences::sync_key(uint32_t key) {
  if (this->nvs_handle == 0)
    return false;
  auto it =
      std::find_if(s_pending_save.begin(), s_pending_save.end(), [key](const NVSData &d) { return d.key == key; });
  if (it == s_pending_save.end())
    return true;
  // On failure the save stays queued, so the global sync retries it
  bool changed;
  esp_err_t err = this->write_if_changed_(*it, &changed);
  if (err == ESP_OK && changed)
    err = nvs_commit(this->nvs_handle);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Writing key %" PRIu32 " failed: %s", key, esp_err_to_name(err));
    return false;
  }
  s_pending_save.erase(it);
  return true;
}

bool ESP32Preferences::reset() {
  ESP_LOGD(TAG, "Erasing storage");
  s_pending_save.clear();
#ifdef USE_ESP32_RTC_PREFERENCES_STORAGE
  // Invalidate RTC-backed preferences too (checksum will no longer match). current_rtc_offset_ is
  // deliberately left alone: existing backends keep pointing at their allocated slots, and reset()
  // is always followed by a restart (same reason nvs_handle is zeroed below).
  memset(s_rtc_storage, 0, sizeof(s_rtc_storage));
#endif

  nvs_flash_deinit();
  nvs_flash_erase();
  // Make the handle invalid to prevent any saves until restart
  this->nvs_handle = 0;
  return true;
}

static ESP32Preferences s_preferences;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

ESP32Preferences *get_preferences() { return &s_preferences; }

void setup_preferences() {
  s_preferences.open();
  global_preferences = &s_preferences;
}

}  // namespace esphome::esp32

namespace esphome {
ESPPreferences *global_preferences;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
}  // namespace esphome

#endif  // USE_ESP32
