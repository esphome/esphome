#ifdef USE_ESP32

#include "preferences.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/preferences_rtc.h"
#include <esp_attr.h>
#include <esp_idf_version.h>
#include <esp_system.h>
#include <nvs_flash.h>
#include <soc/soc_caps.h>
#include <cstddef>
#include <cstring>

#ifdef USE_ESP32_NVS_PLAINTEXT_MIGRATION
#include <esp_efuse.h>
#include <esp_partition.h>
// Also catches ESP-IDF builds that link arduino-esp32 as a component, which config validation cannot see
#if defined(USE_ARDUINO) && !defined(CLANG_TIDY)
#error "migrate_plaintext cannot be used with arduino-esp32: initArduino() starts NVS before the data is moved"
#endif
#endif

namespace esphome::esp32 {

ESPHOME_LOG_TAG(TAG, "preferences");

// A value waiting for the flash write. The values are packed one after the other in one heap block.
struct NVSData {
  uint32_t key;
  uint16_t len;
  uint8_t data[];
  static size_t size_for(size_t len) { return (offsetof(NVSData, data) + len + 3) & ~size_t{3}; }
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

// NOLINTBEGIN(cppcoreguidelines-avoid-non-const-global-variables)
static uint8_t *s_pending_save{nullptr};
static size_t s_pending_size{0};
// NOLINTEND(cppcoreguidelines-avoid-non-const-global-variables)

static NVSData *pending_at(size_t pos) { return reinterpret_cast<NVSData *>(s_pending_save + pos); }

static NVSData *find_pending(uint32_t key) {
  for (size_t pos = 0; pos < s_pending_size;) {
    NVSData *save = pending_at(pos);
    if (save->key == key)
      return save;
    pos += NVSData::size_for(save->len);
  }
  return nullptr;
}

static void clear_pending() {
  RAMAllocator<uint8_t>().deallocate(s_pending_save, s_pending_size);
  s_pending_save = nullptr;
  s_pending_size = 0;
}

// Does not free an empty block: save() still needs it
static void remove_pending(NVSData *save) {
  auto *start = reinterpret_cast<uint8_t *>(save);
  const size_t size = NVSData::size_for(save->len);
  s_pending_size -= size;
  memmove(start, start + size, s_pending_save + s_pending_size - start);
}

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

struct RtcStore {
  static constexpr size_t STEP = 4;
  static constexpr size_t MAX_RECORD = sizeof(s_rtc_storage);
  size_t size() const { return sizeof(s_rtc_storage); }
  // No search after a power-on or brownout (garbage). A deep sleep wake keeps RTC memory and can run new firmware
  // (ota.on_end can enter deep sleep), so it is searched like a reset.
  bool kept() const {
    const esp_reset_reason_t reason = esp_reset_reason();
    return reason != ESP_RST_POWERON && reason != ESP_RST_BROWNOUT;
  }
  bool read(size_t at, uint8_t *dest, size_t n) const {
    memcpy(dest, reinterpret_cast<const uint8_t *>(s_rtc_storage) + at, n);
    return true;
  }
  bool write(size_t at, const uint8_t *src, size_t n) const {
    memcpy(reinterpret_cast<uint8_t *>(s_rtc_storage) + at, src, n);
    return true;
  }
  const uint8_t *snapshot(bool take) const {
    return rtc_pref_snapshot(take, RTC_PREF_SIZE_WORDS,
                             [](uint32_t *words) { memcpy(words, s_rtc_storage, sizeof(s_rtc_storage)); });
  }
};

#endif  // USE_ESP32_RTC_PREFERENCES_STORAGE

// open() runs from app_main() before the logger is initialized, so any failure
// must be deferred until after global_logger is set. This is emitted from the
// first make_preference() call, which runs from the generated setup() after
// log->pre_setup() has run at EARLY_INIT priority.
static esp_err_t s_open_err = ESP_OK;    // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static bool s_partition_erased = false;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

#ifdef USE_ESP32_NVS_PLAINTEXT_MIGRATION
// Moves a plaintext NVS partition into encrypted NVS instead of losing it.
//
// Before the encrypted nvs_flash_init(), a partition found to hold plaintext entries is read in full and held in RAM,
// and the entries are written back once encryption is on. All namespaces are moved, not only ESPHome's: BLE bonds and
// the Thread dataset live in their own. Values that cannot be read are lost and counted as such in the log.

// Nothing is moved unless at least this many entries were copied. Encrypted data read as plaintext fails the CRC of
// each entry, so this keeps a chance pass of one CRC from starting a migration.
static constexpr size_t MIGRATION_MIN_ENTRIES = 2;

// Header of one entry in the migration buffer, the value follows it.
struct MigrationRecord {
  nvs_entry_info_t info;
  uint32_t length;
};

// Outcome, logged from the first make_preference() call like s_open_err.
struct MigrationResult {
  esp_err_t err{ESP_OK};
  esp_err_t erase_err{ESP_OK};  // the entries can still be moved, but the old plaintext may stay in flash
  uint32_t moved{0};
  uint32_t failed{0};
};
static MigrationResult s_migration;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

// Every fixed-size NVS value. The low nibble of a fixed-size type is its size.
union MigrationScalar {
  uint8_t u8;
  int8_t i8;
  uint16_t u16;
  int16_t i16;
  uint32_t u32;
  int32_t i32;
  uint64_t u64;
  int64_t i64;
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 1, 0)
  float f;
  double d;
#endif
};

// Reads one value of any type as raw bytes. With out=null, only sets length to the size the value needs.
static esp_err_t migration_read_value(nvs_handle_t handle, nvs_type_t type, const char *key, uint8_t *out,
                                      size_t *length) {
  if (type == NVS_TYPE_STR)  // length includes the terminating null
    return nvs_get_str(handle, key, reinterpret_cast<char *>(out), length);
  if (type == NVS_TYPE_BLOB)
    return nvs_get_blob(handle, key, out, length);
  MigrationScalar value;
  esp_err_t err;
  switch (type) {
    case NVS_TYPE_U8:
      err = nvs_get_u8(handle, key, &value.u8);
      break;
    case NVS_TYPE_I8:
      err = nvs_get_i8(handle, key, &value.i8);
      break;
    case NVS_TYPE_U16:
      err = nvs_get_u16(handle, key, &value.u16);
      break;
    case NVS_TYPE_I16:
      err = nvs_get_i16(handle, key, &value.i16);
      break;
    case NVS_TYPE_U32:
      err = nvs_get_u32(handle, key, &value.u32);
      break;
    case NVS_TYPE_I32:
      err = nvs_get_i32(handle, key, &value.i32);
      break;
    case NVS_TYPE_U64:
      err = nvs_get_u64(handle, key, &value.u64);
      break;
    case NVS_TYPE_I64:
      err = nvs_get_i64(handle, key, &value.i64);
      break;
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 1, 0)
    case NVS_TYPE_FLOAT:
      err = nvs_get_float(handle, key, &value.f);
      break;
    case NVS_TYPE_DOUBLE:
      err = nvs_get_double(handle, key, &value.d);
      break;
#endif
    default:
      return ESP_ERR_NOT_SUPPORTED;
  }
  *length = type & 0x0f;
  if (err == ESP_OK && out != nullptr)
    memcpy(out, &value, *length);
  return err;
}

// Writes back a value migration_read_value() read, so type is one it accepted.
static esp_err_t migration_write_value(nvs_handle_t handle, nvs_type_t type, const char *key, const uint8_t *in,
                                       size_t length) {
  if (type == NVS_TYPE_STR)
    return nvs_set_str(handle, key, reinterpret_cast<const char *>(in));
  if (type == NVS_TYPE_BLOB)
    return nvs_set_blob(handle, key, in, length);
  MigrationScalar value;
  memcpy(&value, in, length);
  switch (type) {
    case NVS_TYPE_U8:
      return nvs_set_u8(handle, key, value.u8);
    case NVS_TYPE_I8:
      return nvs_set_i8(handle, key, value.i8);
    case NVS_TYPE_U16:
      return nvs_set_u16(handle, key, value.u16);
    case NVS_TYPE_I16:
      return nvs_set_i16(handle, key, value.i16);
    case NVS_TYPE_U32:
      return nvs_set_u32(handle, key, value.u32);
    case NVS_TYPE_I32:
      return nvs_set_i32(handle, key, value.i32);
    case NVS_TYPE_U64:
      return nvs_set_u64(handle, key, value.u64);
    case NVS_TYPE_I64:
      return nvs_set_i64(handle, key, value.i64);
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 1, 0)
    case NVS_TYPE_FLOAT:
      return nvs_set_float(handle, key, value.f);
    case NVS_TYPE_DOUBLE:
      return nvs_set_double(handle, key, value.d);
#endif
    default:
      return ESP_ERR_NVS_TYPE_MISMATCH;
  }
}

// Walks every entry of the initialized plaintext partition. With buffer=null, only adds up the space the records need
// in used; otherwise also copies them into buffer and counts the entries that cannot be read in lost. Sets count to the
// number of entries copied or to copy.
static esp_err_t migration_scan(uint8_t *buffer, size_t capacity, size_t *used, size_t *count, MigrationResult &lost) {
  size_t pos = 0;
  *count = 0;
  nvs_iterator_t it = nullptr;
  esp_err_t err = nvs_entry_find(NVS_DEFAULT_PART_NAME, nullptr, NVS_TYPE_ANY, &it);
  esp_err_t copy_err = ESP_OK;
  while (err == ESP_OK) {
    nvs_entry_info_t info;
    nvs_entry_info(it, &info);
    nvs_handle_t handle;
    esp_err_t read_err = nvs_open_from_partition(NVS_DEFAULT_PART_NAME, info.namespace_name, NVS_READONLY, &handle);
    if (read_err == ESP_OK) {
      size_t length = 0;
      read_err = migration_read_value(handle, info.type, info.key, nullptr, &length);
      const size_t record_size = sizeof(MigrationRecord) + length;
      if (read_err == ESP_OK && buffer != nullptr) {
        if (pos + record_size > capacity) {
          copy_err = ESP_ERR_NVS_NOT_ENOUGH_SPACE;  // a value the first pass could not read
        } else {
          const MigrationRecord record{info, static_cast<uint32_t>(length)};
          memcpy(buffer + pos, &record, sizeof(record));
          read_err = migration_read_value(handle, info.type, info.key, buffer + pos + sizeof(record), &length);
        }
      }
      nvs_close(handle);
      if (read_err == ESP_OK && copy_err == ESP_OK) {
        pos += record_size;
        (*count)++;
      }
    }
    if (copy_err != ESP_OK)
      break;
    // An entry that cannot be read is discarded with the rest: count it as lost, once
    if (read_err != ESP_OK && buffer != nullptr) {
      lost.failed++;
      lost.err = read_err;
    }
    err = nvs_entry_next(&it);
  }
  nvs_release_iterator(it);
  *used = pos;
  if (copy_err != ESP_OK)
    return copy_err;
  return err == ESP_ERR_NVS_NOT_FOUND ? ESP_OK : err;
}

// Copies a plaintext partition into buffer, as MigrationRecords, without changing it. Returns the size used, or 0 when
// there is nothing to move.
//
// The partition is opened through a read-only copy: the partition layer refuses every write and erase on it, so NVS
// cannot change the data while loading it. NVS checks the CRC of every entry on load and tries to erase the ones that
// fail, which the read-only partition refuses, so encrypted data fails to open. So does a plaintext partition holding
// anything the loader would repair. All of these end here, as does a blank partition, silently, and the default
// handling runs as without the migration.
static size_t migration_read_plaintext(RAMUniquePtr<uint8_t[]> &buffer) {
  const esp_partition_t *partition =
      esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_NVS, NVS_DEFAULT_PART_NAME);
  if (partition == nullptr)
    return 0;
  esp_partition_t read_only_partition = *partition;
  read_only_partition.readonly = true;  // NVS keeps this pointer until the deinit below
  if (nvs_flash_init_partition_ptr(&read_only_partition) != ESP_OK)
    return 0;

  size_t size = 0;
  size_t count = 0;
  MigrationResult lost;
  esp_err_t err = migration_scan(nullptr, 0, &size, &count, lost);
  if (err == ESP_OK && count >= MIGRATION_MIN_ENTRIES) {
    buffer = RAMAllocator<uint8_t>().make_unique_array_for_overwrite(size);
    err = buffer == nullptr ? ESP_ERR_NO_MEM : migration_scan(buffer.get(), size, &size, &count, lost);
  }
  nvs_flash_deinit_partition(NVS_DEFAULT_PART_NAME);
  if (err != ESP_OK || count < MIGRATION_MIN_ENTRIES) {
    buffer.reset();         // freed before the NVS init that follows
    s_migration.err = err;  // ESP_OK when there was too little to move, which is not worth a log line
    return 0;
  }
  s_migration = lost;
  return size;
}

// Writes back what migration_read_plaintext() kept, right after the encrypted nvs_flash_init().
static void migration_restore(const uint8_t *buffer, size_t size) {
  for (size_t pos = 0; pos < size;) {
    const uint8_t *data = buffer + pos;
    MigrationRecord record;
    memcpy(&record, data, sizeof(record));
    nvs_handle_t handle;
    esp_err_t err = nvs_open(record.info.namespace_name, NVS_READWRITE, &handle);
    if (err == ESP_OK) {
      err = migration_write_value(handle, record.info.type, record.info.key, data + sizeof(record), record.length);
      if (err == ESP_OK)
        err = nvs_commit(handle);
      nvs_close(handle);
    }
    if (err == ESP_OK) {
      s_migration.moved++;
    } else {
      s_migration.failed++;
      s_migration.err = err;
    }
    pos += sizeof(MigrationRecord) + record.length;
  }
}

// Replaces nvs_flash_init() when the migration is built in. The partition is erased before the encrypted init: that
// init would discard the current plaintext entries, but older values already marked erased stay readable in flash. If
// the encryption key cannot be read or created, the init fails and every entry is reported as lost.
static esp_err_t migration_flash_init() {
#ifdef CONFIG_NVS_SEC_HMAC_EFUSE_KEY_ID  // only missing from the tooling builds, which lack the HMAC scheme
  // The first encrypted init burns the key, after the erase: once it is there, the plaintext is gone
  const auto key_block = static_cast<esp_efuse_block_t>(EFUSE_BLK_KEY0 + CONFIG_NVS_SEC_HMAC_EFUSE_KEY_ID);
  if (esp_efuse_get_key_purpose(key_block) == ESP_EFUSE_KEY_PURPOSE_HMAC_UP)
    return nvs_flash_init();
#endif
  RAMUniquePtr<uint8_t[]> buffer;
  const size_t size = migration_read_plaintext(buffer);
  if (size != 0)
    s_migration.erase_err = nvs_flash_erase_partition(NVS_DEFAULT_PART_NAME);
  const esp_err_t init_err = nvs_flash_init();
  if (size != 0) {
    migration_restore(buffer.get(), size);
    // Without NVS every write-back fails: report why NVS did not start instead of each write's error
    if (init_err != ESP_OK)
      s_migration.err = init_err;
  }
  return init_err;
}

static void migration_log_result() {
  if (s_migration.failed > 0) {
    ESP_LOGE(TAG, "Moved %" PRIu32 " entries to encrypted NVS, %" PRIu32 " lost. Last error: %s", s_migration.moved,
             s_migration.failed, esp_err_to_name(s_migration.err));
  } else if (s_migration.err != ESP_OK) {
    ESP_LOGE(TAG, "Could not move plaintext NVS to encrypted NVS: %s", esp_err_to_name(s_migration.err));
  } else if (s_migration.moved > 0) {
    ESP_LOGI(TAG, "Moved %" PRIu32 " entries to encrypted NVS", s_migration.moved);
  }
  if (s_migration.erase_err != ESP_OK) {
    ESP_LOGE(TAG, "Could not erase the plaintext NVS, old values may remain in flash: %s",
             esp_err_to_name(s_migration.erase_err));
  }
  s_migration = {};
}
#endif  // USE_ESP32_NVS_PLAINTEXT_MIGRATION

bool ESP32PreferenceBackend::save(const uint8_t *data, size_t len) {
  if (!this->is_valid() || len > UINT16_MAX)
    return false;
#ifdef USE_ESP32_RTC_PREFERENCES_STORAGE
  if (this->storage == PreferenceStorage::PREFERENCE_STORAGE_RTC)
    return rtc_pref_save(RtcStore{}, this->rtc_offset, this->key, this->length_words * 4u, data, len);
#endif
  NVSData *save = find_pending(this->key);
  if (save == nullptr || save->len != len) {
    // PSRAM when there is some; a failure keeps the values that are already waiting
    uint8_t *block = RAMAllocator<uint8_t>().reallocate(s_pending_save, s_pending_size + NVSData::size_for(len));
    if (block == nullptr) {
      ESP_LOGE(TAG, "No memory to save key %" PRIu32 ", length=%zu", this->key, len);
      return false;
    }
    s_pending_save = block;
    // Look it up again, the block may have moved
    if (save != nullptr)
      remove_pending(find_pending(this->key));
    save = pending_at(s_pending_size);
    *save = {.key = this->key, .len = static_cast<uint16_t>(len)};
    s_pending_size += NVSData::size_for(len);
  }
  memcpy(save->data, data, len);
  ESP_LOGVV(TAG, "s_pending_save: key: %" PRIu32 ", len: %zu", this->key, len);
  return true;
}

// RTC memory does not survive a power loss, so only an NVS preference syncs
bool ESP32PreferenceBackend::sync() {
  return this->storage == PreferenceStorage::PREFERENCE_STORAGE_NVS && get_preferences()->sync_key(this->key);
}

bool ESP32PreferenceBackend::load(uint8_t *data, size_t len) {
  if (!this->is_valid())
    return false;
#ifdef USE_ESP32_RTC_PREFERENCES_STORAGE
  if (this->storage == PreferenceStorage::PREFERENCE_STORAGE_RTC)
    return rtc_pref_load(RtcStore{}, this->rtc_offset, this->key, this->length_words * 4u, data, len);
#endif
  // A value not written yet is newer than the stored one
  if (const NVSData *save = find_pending(this->key); save != nullptr) {
    if (save->len != len)
      return false;
    memcpy(data, save->data, len);
    return true;
  }

  char key_name[KEY_NAME_MAX_SIZE];
  const esp_err_t err = nvs_read_value(get_preferences()->nvs_handle, this->key, key_name, data, len);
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
  this->nvs_handle = 0;
#ifdef USE_ESP32_NVS_PLAINTEXT_MIGRATION
  esp_err_t err = migration_flash_init();
#else
  esp_err_t err = nvs_flash_init();
#endif
  if (err == ESP_OK)
    err = nvs_open(ESPHOME_NAMESPACE, NVS_READWRITE, &this->nvs_handle);

  Metadata metadata{};
  bool adopt_latest_format = false;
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
    // Erasing fixes only a full partition or one in a newer format; otherwise run this boot without preferences
    if (err != ESP_ERR_NVS_NO_FREE_PAGES && err != ESP_ERR_NVS_NEW_VERSION_FOUND && err != ESP_ERR_NVS_NOT_ENOUGH_SPACE)
      return;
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

// open() runs before the logger exists, so its outcome is logged from the first make_preference() call, whichever
// storage that call asks for. Each message is cleared once logged.
static void log_deferred_open_result(uint32_t nvs_handle) {
  if (s_open_err != ESP_OK) {
    const LogString *outcome = nvs_handle == 0      ? LOG_STR("NVS unavailable")
                               : s_partition_erased ? LOG_STR("erased the whole NVS partition")
                                                    : LOG_STR("erased the stored preferences");
    ESP_LOGW(TAG, "Open failed: %s - %s", esp_err_to_name(s_open_err), LOG_STR_ARG(outcome));
    s_open_err = ESP_OK;
  }
#ifdef USE_ESP32_NVS_PLAINTEXT_MIGRATION
  migration_log_result();
#endif
}

ESPPreferenceObject ESP32Preferences::make_preference(size_t length, uint32_t type, bool in_flash) {
  log_deferred_open_result(this->nvs_handle);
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
  log_deferred_open_result(this->nvs_handle);
  return ESPPreferenceObject(this->make_backend_(type));
}

ESP32PreferenceBackend ESP32Preferences::make_backend_(uint32_t type) const {
  ESP32PreferenceBackend backend;
  backend.storage = PreferenceStorage::PREFERENCE_STORAGE_NVS;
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
  ESP32PreferenceBackend pref;
  pref.key = type;
  pref.storage = PreferenceStorage::PREFERENCE_STORAGE_RTC;
  pref.rtc_offset = this->current_rtc_offset_ * 4u;
  pref.length_words = static_cast<uint8_t>(length_words);
  this->current_rtc_offset_ += static_cast<uint16_t>(total_words);

  return ESPPreferenceObject(pref);
}
#endif  // USE_ESP32_RTC_PREFERENCES_STORAGE

bool ESP32Preferences::sync() {
  if (s_pending_save == nullptr)
    return true;
  // No handle after reset() or a failed open, both already logged
  if (this->nvs_handle == 0) {
    clear_pending();
    return false;
  }

  int cached = 0, written = 0, failed = 0;
  esp_err_t last_err = ESP_OK;
  uint32_t last_key = 0;

  for (size_t pos = 0; pos < s_pending_size;) {
    const NVSData &save = *pending_at(pos);
    pos += NVSData::size_for(save.len);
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
  clear_pending();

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
  const uint8_t *const data = save.data;
  const size_t len = save.len;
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
  NVSData *save = find_pending(key);
  if (save == nullptr)
    return true;
  // On failure the save stays queued, so the global sync retries it
  bool changed;
  esp_err_t err = this->write_if_changed_(*save, &changed);
  if (err == ESP_OK && changed)
    err = nvs_commit(this->nvs_handle);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Writing key %" PRIu32 " failed: %s", key, esp_err_to_name(err));
    return false;
  }
  remove_pending(save);
  if (s_pending_size == 0)
    clear_pending();
  return true;
}

bool ESP32Preferences::reset() {
  ESP_LOGD(TAG, "Erasing storage");
  clear_pending();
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
