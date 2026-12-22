#pragma once
#include "esphome/core/defines.h"

#ifdef USE_NRF52_OTA_BACKEND
#include "ota_backend.h"

#include <cstddef>
#include <cstdint>

struct flash_area;

namespace esphome::ota {

/// OTA backend for nRF52 with the minimal no-SoftDevice stage2 loader.
///
/// Images are written to slot1 together with their CRC32 and MD5. The stage2
/// loader copies a validated slot1 image to slot0 on the next boot.
class ZephyrOTABackend final {
 public:
  OTAResponseTypes begin(size_t image_size, OTAType ota_type = OTA_TYPE_UPDATE_APP);
  void set_update_md5(const char *md5);
  OTAResponseTypes write(uint8_t *data, size_t len);
  OTAResponseTypes end();
  void abort();
  static constexpr bool supports_compression() { return false; }

 protected:
  struct MD5Context {
    uint32_t state[4];
    uint64_t total_bytes;
    uint8_t buffer[64];
    size_t buffer_len;
  };

  bool flush_buffer_();
  void close_areas_();
  void reset_state_();
  void md5_init_();
  void md5_update_(const uint8_t *data, size_t len);
  void md5_final_(uint8_t digest[16]);

  UpdateLock lock_;
  const struct flash_area *slot1_area_{nullptr};
  const struct flash_area *meta_area_{nullptr};
  uint8_t buffer_[256];
  size_t buffer_len_{0};
  size_t write_offset_{0};
  size_t total_size_{0};
  size_t max_size_{0};
  uint32_t crc_{0xFFFFFFFF};
  MD5Context md5_{};
  uint8_t expected_md5_[16]{};
  bool md5_set_{false};
  bool md5_valid_{true};
  bool active_{false};
};

std::unique_ptr<ZephyrOTABackend> make_ota_backend();

}  // namespace esphome::ota
#endif  // USE_NRF52_OTA_BACKEND
