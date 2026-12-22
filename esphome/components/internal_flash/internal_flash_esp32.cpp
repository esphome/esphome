#ifdef USE_ESP32

#include "internal_flash.h"

#include <esp_task_wdt.h>

#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#ifdef OTA_PARTITION_TABLE_CALLBACK_COUNT
#include "esphome/components/ota/ota_backend.h"
#endif

namespace esphome::internal_flash {

ESPHOME_LOG_TAG(TAG, "internal_flash");

using storage::StorageError;

// A large erase is split so the watchdog is fed between parts
static constexpr uint32_t ERASE_CHUNK_BYTES = 64 * 1024;

// On a task the watchdog does not watch, esp_task_wdt_reset() logs an error, so feed it only on a watched task
static void feed_wdt() {
#ifdef USE_ESP32_TASK_WDT
  if (esp_task_wdt_status(nullptr) == ESP_OK)
    esp_task_wdt_reset();
#endif
}

static StorageError to_storage_error(esp_err_t err) {
  switch (err) {
    case ESP_OK:
      return StorageError::STORAGE_ERROR_NONE;
    case ESP_ERR_NOT_ALLOWED:
      return StorageError::STORAGE_ERROR_READ_ONLY;
    case ESP_ERR_INVALID_ARG:
    case ESP_ERR_INVALID_SIZE:
      return StorageError::STORAGE_ERROR_INVALID;
    default:
      return StorageError::STORAGE_ERROR_IO;
  }
}

void InternalFlash::setup() {
  this->partition_ = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, this->label_);
  if (this->partition_ == nullptr) {
    this->mark_failed(LOG_STR("Data partition not found"));
    return;
  }
  switch (this->partition_->subtype) {
    case ESP_PARTITION_SUBTYPE_DATA_OTA:
    case ESP_PARTITION_SUBTYPE_DATA_PHY:
    case ESP_PARTITION_SUBTYPE_DATA_NVS:
    case ESP_PARTITION_SUBTYPE_DATA_COREDUMP:
    case ESP_PARTITION_SUBTYPE_DATA_NVS_KEYS:
    case ESP_PARTITION_SUBTYPE_DATA_EFUSE_EM:
      this->mark_failed(LOG_STR("Partition is used by the system"));
      return;
    default:
      break;
  }
  // Erased encrypted flash does not read back as 0xFF, and a write is not limited to clearing bits
  if (this->partition_->encrypted) {
    this->mark_failed(LOG_STR("Encrypted partitions are not supported"));
    return;
  }
  const uint32_t block_count = this->partition_->size / this->partition_->erase_size;
  if (block_count < 2) {
    this->mark_failed(LOG_STR("Partition is smaller than two sectors"));
    return;
  }
  auto &geometry = this->geometry_;
  geometry.block_size = this->partition_->erase_size;
  geometry.block_count = block_count;
  geometry.flags = storage::BLOCK_FLAG_NEEDS_ERASE;
  if (this->partition_->readonly)
    geometry.flags |= storage::BLOCK_FLAG_READ_ONLY;
  this->media_changed_();
#ifdef OTA_PARTITION_TABLE_CALLBACK_COUNT
  ota::add_partition_table_callback([this]() { this->drop_partition_(); });
#endif
}

#ifdef OTA_PARTITION_TABLE_CALLBACK_COUNT
// Called just before an OTA update of the partition table frees the partition descriptor
void InternalFlash::drop_partition_() {
  const std::scoped_lock lock{this->mutex_};
  this->partition_ = nullptr;
  this->geometry_.block_count = 0;
  this->media_changed_();
  ESP_LOGW(TAG, "Partition table replaced; partition '%s' closed until restart", this->label_);
}
#endif

void InternalFlash::dump_config() {
  ESP_LOGCONFIG(TAG, "Internal flash:\n  Partition: %s", this->label_);
  if (this->partition_ != nullptr) {
    ESP_LOGCONFIG(TAG, "  Address: 0x%06" PRIX32, this->partition_->address);
  }
  this->dump_geometry_(TAG);
}

StorageError InternalFlash::device_read(uint32_t block, uint32_t offset, void *buf, uint32_t len) {
  return to_storage_error(esp_partition_read(this->partition_, block * this->geometry_.block_size + offset, buf, len));
}

StorageError InternalFlash::device_program(uint32_t block, uint32_t offset, const void *buf, uint32_t len) {
  return to_storage_error(esp_partition_write(this->partition_, block * this->geometry_.block_size + offset, buf, len));
}

StorageError InternalFlash::device_erase(uint32_t block, uint32_t count) {
  uint32_t address = block * this->geometry_.block_size;
  uint32_t remaining = count * this->geometry_.block_size;
  while (remaining != 0) {
    const uint32_t size = clamp_at_most(remaining, ERASE_CHUNK_BYTES);
    const esp_err_t err = esp_partition_erase_range(this->partition_, address, size);
    if (err != ESP_OK)
      return to_storage_error(err);
    address += size;
    remaining -= size;
    feed_wdt();
  }
  return StorageError::STORAGE_ERROR_NONE;
}

}  // namespace esphome::internal_flash

#endif  // USE_ESP32
