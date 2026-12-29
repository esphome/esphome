#pragma once
#ifdef USE_ESP32
#include "ota_backend.h"

#include "esphome/components/md5/md5.h"
#include "esphome/core/defines.h"

#include <esp_ota_ops.h>

namespace esphome::ota {

#ifdef USE_OTA_PARTITIONS
// Staging buffer holds the entire partition table for verification before any flash op.
static constexpr size_t PARTITION_TABLE_BUFFER_SIZE = ESP_PARTITION_TABLE_MAX_LEN;  // 0xC00

void get_running_app_position(uint32_t &offset, size_t &size);
/// Fills the running app position cache. Call from setup() on the main loop, before anything that can reach
/// get_running_app_position() from another task is registered, so those calls only read the cache.
inline void prime_running_app_position() {
  uint32_t offset;
  size_t size;
  get_running_app_position(offset, size);
}
#endif

/// The running app partition, or nullptr if the partition table no longer lists it. After a partition table
/// update in this boot, esp_ota_get_running_partition() still returns its cached descriptor, which was freed,
/// so with partition access the partition is looked up again by address.
#ifdef USE_OTA_PARTITIONS
const esp_partition_t *get_running_app_partition();
#else
inline const esp_partition_t *get_running_app_partition() { return esp_ota_get_running_partition(); }
#endif

#ifdef USE_OTA_ROLLBACK
#ifdef USE_OTA_PARTITIONS
/// Marks the running app valid if it is also the boot partition. Marking acts on the partition selected for the
/// next boot, so after an app update this does nothing rather than confirm an image that has never booted.
/// Returns false only if the running app is still pending verification afterwards.
bool confirm_running_app();
/// True once a partition table update unloaded the partition list in this boot. Until the reboot, confirming reads
/// ESP-IDF's freed running descriptor and would mark the newly selected boot slot valid, so nothing confirms.
bool partitions_unloaded();
#else
constexpr bool partitions_unloaded() { return false; }
#endif
#endif

class IDFOTABackend final {
 public:
  OTAResponseTypes begin(size_t image_size, ota::OTAType ota_type = ota::OTA_TYPE_UPDATE_APP);
  void set_update_md5(const char *md5);
  OTAResponseTypes write(uint8_t *data, size_t len);
  OTAResponseTypes end();
  void abort();
  static constexpr bool supports_compression() { return false; }

 protected:
  OTAResponseTypes hold_lock_if_ok_(OTAResponseTypes result) {
    if (result == OTA_RESPONSE_OK)
      this->lock_.hold_until_reboot();
    return result;
  }
#ifdef USE_OTA_PARTITIONS
  // copy_dest_part non-null means the running app must be copied INTO this slot of the current
  // table before the new partition table is committed. The destination is in the current table
  // because that's where esp_partition_copy can write; once the new table replaces it, the same
  // flash region becomes target_app_index in the new table.
  struct PartitionTablePlan {
    int target_app_index{-1};
    const esp_partition_t *copy_dest_part{nullptr};
  };

  OTAResponseTypes validate_new_partition_table_(uint32_t running_app_offset, size_t running_app_size,
                                                 PartitionTablePlan &plan);
  OTAResponseTypes update_partition_table_();
  OTAResponseTypes register_and_validate_partition_table_part_();
  // Defined in ota_bootloader_esp_idf.cpp:
  OTAResponseTypes register_and_validate_bootloader_part_();
  OTAResponseTypes prepare_bootloader_update_(size_t image_size);
  OTAResponseTypes setup_bootloader_staging_();
  OTAResponseTypes finalize_bootloader_update_(esp_err_t ota_end_err);

  // The OTA types that flow through esp_ota_begin/write/end. Partition-table updates take a
  // separate code path that buffers the table in RAM and never touches the OTA handle.
  bool is_app_or_bootloader_update_() const {
    return this->ota_type_ == ota::OTA_TYPE_UPDATE_APP || this->ota_type_ == ota::OTA_TYPE_UPDATE_BOOTLOADER;
  }
#endif

 private:
  // Erases the partition 64 KiB ahead of the write cursor; esp_ota_resume() gives a handle that never erases.
  OTAResponseTypes erase_ahead_(size_t len);
#ifdef USE_OTA_DELTA
  OTAResponseTypes write_app_(const uint8_t *data, size_t len);
  OTAResponseTypes begin_app_(size_t image_size);
  OTAResponseTypes begin_delta_(size_t image_size);
  OTAResponseTypes delta_write_(const uint8_t *data, size_t len);
  OTAResponseTypes delta_end_();
  OTAResponseTypes delta_flush_();
  void delta_deinit_();
  static esp_err_t delta_read_cb(uint8_t *buf, size_t size, int src_offset, void *user_data);
  static esp_err_t delta_write_cb(const uint8_t *buf, size_t size, void *user_data);
#endif
#ifdef USE_OTA_SIGNED_VERIFICATION_MULTI_KEY
  // Accept an image signed by any key the running app trusts (up to 3 blocks),
  // so rotation and backup keys work. Fails closed. Covers app and bootloader.
  bool verify_signed_image_(const esp_partition_t *incoming);
#endif
  // Largest alignment first: md5_'s digest_ is alignas(32) on DMA-SHA variants. The byte-sized fields go before the
  // char arrays so only tail padding remains.
  md5::MD5Digest md5_{};
  esp_ota_handle_t update_handle_{0};
  const esp_partition_t *partition_{nullptr};
  size_t written_{0};     // Bytes handed to esp_ota_write()
  size_t erased_end_{0};  // Erased up to this partition offset; must stay >= written_
#ifdef USE_OTA_DELTA
  static constexpr size_t DELTA_HEADER_SIZE = 64;
  static constexpr size_t DELTA_IO_SIZE = 4096;
  void *delta_handle_{nullptr};
  const esp_partition_t *delta_base_{nullptr};  // The running app; set only for a delta update
  // Read cache of the running app, then the write buffer (at DELTA_IO_SIZE)
  RAMUniquePtr<uint8_t[]> delta_buf_;
  size_t delta_rbuf_start_{SIZE_MAX};
  size_t delta_wlen_{0};
#endif
#ifdef USE_OTA_PARTITIONS
  size_t buf_written_{0};
  size_t image_size_{0};
  const esp_partition_t *partition_table_part_{nullptr};
  const esp_partition_t *bootloader_part_{nullptr};
#endif
  UpdateLock lock_;
  bool md5_set_{false};
#ifdef USE_OTA_PARTITIONS
  ota::OTAType ota_type_{ota::OTA_TYPE_UPDATE_APP};
#endif
#ifdef USE_OTA_DELTA
  uint8_t delta_header_len_{0};  // Counts the whole header; only the magic and base SHA-256 are kept
  uint8_t delta_error_{OTA_RESPONSE_ERROR_DELTA_PATCH};
  uint8_t delta_header_[4 + 32];
#endif
  char expected_bin_md5_[32];
#ifdef USE_OTA_PARTITIONS
  // Only resident during an active OTA: the backend is constructed per connection and destroyed on
  // cleanup_connection_(). Aligned for the esp_partition_info_t reads; it takes a byte of tail padding.
  alignas(4) uint8_t buf_[PARTITION_TABLE_BUFFER_SIZE];
#endif
};

std::unique_ptr<IDFOTABackend> make_ota_backend();

}  // namespace esphome::ota
#endif  // USE_ESP32
