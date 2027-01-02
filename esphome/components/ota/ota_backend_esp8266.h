#pragma once
#ifdef USE_ESP8266
#include "ota_backend.h"

#include "esphome/components/md5/md5.h"
#include "esphome/core/defines.h"
#include "esphome/core/helpers.h"

#include <memory>

namespace esphome::ota {

/// OTA backend for ESP8266 using native SDK functions.
/// This implementation bypasses the Arduino Updater library to save ~228 bytes of RAM
/// by not having a global Update object in .bss.
class ESP8266OTABackend final {
 public:
  OTAResponseTypes begin(size_t image_size, OTAType ota_type = OTA_TYPE_UPDATE_APP);
  void set_update_md5(const char *md5);
  OTAResponseTypes write(uint8_t *data, size_t len);
  OTAResponseTypes end();
  void abort();
  // Compression supported in all ESP8266 Arduino versions ESPHome supports (>= 2.7.0)
  static constexpr bool supports_compression() { return true; }

 protected:
  UpdateLock lock_;
  /// Erase flash sector if current address is at sector boundary
  bool erase_sector_if_needed_();

  /// Write buffer to flash (does not update address or clear buffer)
  bool flash_write_();

  /// Write buffered data to flash and update MD5
  bool write_buffer_();

  /// Write buffered data to flash without MD5 update (for final padded write)
  bool write_buffer_final_();

  /// Verify the firmware header is valid
  bool verify_end_();

#ifdef USE_OTA_WITHOUT_MD5
  /// End of the image at offset per its segment table, or 0 if it does not fit or fails its checksum
  size_t image_end_(size_t offset);
#endif

  /// Get current flash chip mode from flash header
  uint8_t get_flash_chip_mode_();

  RAMUniquePtr<uint8_t[]> buffer_;
  size_t buffer_size_{0};
  size_t buffer_len_{0};

  uint32_t start_address_{0};
  uint32_t current_address_{0};
  size_t image_size_{0};
  size_t bytes_received_{0};

  md5::MD5Digest md5_{};
  uint8_t expected_md5_[16];  // Fixed-size buffer for 128-bit (16-byte) MD5 digest
  bool md5_set_{false};
};

std::unique_ptr<ESP8266OTABackend> make_ota_backend();

}  // namespace esphome::ota
#endif  // USE_ESP8266
