#ifdef USE_ESP8266
#include "ota_backend_esp8266.h"
#include "ota_backend.h"

#include "esphome/components/esp8266/preferences.h"
#include "esphome/core/application.h"
#include "esphome/core/defines.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#include <Esp.h>
#include <esp8266_peri.h>

#include <algorithm>
#include <cinttypes>

extern "C" {
#include <c_types.h>
#include <eboot_command.h>
#include <flash_hal.h>
#include <flash_utils.h>
#include <spi_flash.h>
#include <user_interface.h>
}

// Note: FLASH_SECTOR_SIZE (0x1000) is already defined in spi_flash_geometry.h

// Flash header offsets
static constexpr uint8_t FLASH_MODE_OFFSET = 2;

// Firmware magic bytes
static constexpr uint8_t FIRMWARE_MAGIC = 0xE9;
static constexpr uint8_t GZIP_MAGIC_1 = 0x1F;
static constexpr uint8_t GZIP_MAGIC_2 = 0x8B;

#ifdef USE_OTA_WITHOUT_MD5
// An OTA platform that uploads without an MD5 asked for the image structure check
static constexpr uint8_t MAX_IMAGE_SEGMENTS = 16;
static constexpr uint8_t IMAGE_CHECKSUM_SEED = 0xEF;
// elf2bin's add_crc() writes the image length and CRC here
static constexpr uint32_t CRC_WORDS_OFFSET = APP_START_OFFSET + 16;
#endif

// ESP8266 flash memory base address (memory-mapped flash starts here)
static constexpr uint32_t FLASH_BASE_ADDRESS = 0x40200000;

// Boot mode extraction from GPI register (bits 16-19 contain boot mode)
static constexpr int BOOT_MODE_SHIFT = 16;
static constexpr int BOOT_MODE_MASK = 0xf;

// Boot mode indicating UART download mode (OTA not possible)
static constexpr int BOOT_MODE_UART_DOWNLOAD = 1;

// Minimum buffer size when memory is constrained
static constexpr size_t MIN_BUFFER_SIZE = 256;

namespace esphome::ota {

ESPHOME_LOG_TAG(TAG, "ota");

std::unique_ptr<ESP8266OTABackend> make_ota_backend() { return make_unique<ESP8266OTABackend>(); }

OTAResponseTypes ESP8266OTABackend::begin(size_t image_size, OTAType ota_type) {
  if (!this->lock_.try_acquire())
    return OTA_RESPONSE_ERROR_UPDATE_BUSY;
  if (ota_type != OTA_TYPE_UPDATE_APP) {
    return OTA_RESPONSE_ERROR_UNSUPPORTED_OTA_TYPE;
  }
  // Handle UPDATE_SIZE_UNKNOWN (0) by calculating available space. A chunked http_request download passes SIZE_MAX,
  // which the sector rounding below would wrap to 0 and start the image at the filesystem
  if (image_size == 0 || image_size == SIZE_MAX) {
    // Round down to sector boundary: subtract one sector, then mask to sector alignment
    // NOLINTNEXTLINE(readability-static-accessed-through-instance)
    image_size = (ESP.getFreeSketchSpace() - FLASH_SECTOR_SIZE) & ~(FLASH_SECTOR_SIZE - 1);
  }

  // Check boot mode - if boot mode is UART download mode,
  // we will not be able to reset into normal mode once update is done
  // NOLINTNEXTLINE(clang-analyzer-core.FixedAddressDereference) -- GPI is MMIO at a fixed address
  int boot_mode = (GPI >> BOOT_MODE_SHIFT) & BOOT_MODE_MASK;
  if (boot_mode == BOOT_MODE_UART_DOWNLOAD) {
    return OTA_RESPONSE_ERROR_INVALID_BOOTSTRAPPING;
  }

  // Check flash configuration - real size must be >= configured size
  // NOLINTNEXTLINE(readability-static-accessed-through-instance)
  if (!ESP.checkFlashConfig(false)) {
    return OTA_RESPONSE_ERROR_WRONG_CURRENT_FLASH_CONFIG;
  }

  // Get current sketch size
  // NOLINTNEXTLINE(readability-static-accessed-through-instance)
  uint32_t sketch_size = ESP.getSketchSize();

  // Size of current sketch rounded to sector boundary
  uint32_t current_sketch_size = (sketch_size + FLASH_SECTOR_SIZE - 1) & (~(FLASH_SECTOR_SIZE - 1));

  // Size of update rounded to sector boundary
  uint32_t rounded_size = (image_size + FLASH_SECTOR_SIZE - 1) & (~(FLASH_SECTOR_SIZE - 1));

  // End of available space for sketch and update (start of filesystem)
  uint32_t update_end_address = FS_start - FLASH_BASE_ADDRESS;

  // Calculate start address for the update (write from end backwards)
  this->start_address_ = (update_end_address > rounded_size) ? (update_end_address - rounded_size) : 0;

  // Check if there's enough space for both current sketch and update
  if (this->start_address_ < current_sketch_size) {
    return OTA_RESPONSE_ERROR_ESP8266_NOT_ENOUGH_SPACE;
  }

  // Allocate buffer for sector writes (use smaller buffer if memory constrained or too fragmented).
  // ESP8266's umm_malloc guarantees 4-byte aligned allocations, which is required for spi_flash_write().
  // RAMAllocator because plain new restarts the device when it fails.
  RAMAllocator<uint8_t> allocator;
  // NOLINTNEXTLINE(readability-static-accessed-through-instance)
  if (ESP.getFreeHeap() > 2 * FLASH_SECTOR_SIZE) {
    this->buffer_size_ = FLASH_SECTOR_SIZE;
    this->buffer_ = allocator.make_unique_array_for_overwrite(FLASH_SECTOR_SIZE);
  }
  if (!this->buffer_) {
    this->buffer_size_ = MIN_BUFFER_SIZE;
    this->buffer_ = allocator.make_unique_array_for_overwrite(MIN_BUFFER_SIZE);
  }
  if (!this->buffer_) {
    return OTA_RESPONSE_ERROR_UNKNOWN;
  }

  this->current_address_ = this->start_address_;
  this->image_size_ = image_size;
  this->bytes_received_ = 0;
  this->buffer_len_ = 0;
  this->md5_set_ = false;

  // Disable WiFi sleep during update
  wifi_set_sleep_type(NONE_SLEEP_T);

  // Prevent preference writes during update
  esp8266::preferences_prevent_write(true);

  // Initialize MD5 computation
  this->md5_.init();

  ESP_LOGD(TAG, "OTA begin: start=0x%08" PRIX32 ", size=%zu", this->start_address_, image_size);

  return OTA_RESPONSE_OK;
}

void ESP8266OTABackend::set_update_md5(const char *md5) {
  // Parse hex string to bytes
  if (parse_hex(md5, this->expected_md5_, 16)) {
    this->md5_set_ = true;
  }
}

OTAResponseTypes ESP8266OTABackend::write(uint8_t *data, size_t len) {
  if (!this->buffer_) {
    return OTA_RESPONSE_ERROR_UNKNOWN;
  }
  // Nothing past the size begin() reserved: with an unknown size (0) that is all the free space up to the filesystem,
  // and a longer image would be written into it (the Arduino Updater of the other platforms checks this too)
  if (len > this->image_size_ - this->bytes_received_) {
    return OTA_RESPONSE_ERROR_ESP8266_NOT_ENOUGH_SPACE;
  }

  size_t written = 0;
  while (written < len) {
    // Calculate how much we can buffer
    size_t to_buffer = std::min(len - written, this->buffer_size_ - this->buffer_len_);
    memcpy(this->buffer_.get() + this->buffer_len_, data + written, to_buffer);
    this->buffer_len_ += to_buffer;
    this->bytes_received_ += to_buffer;
    written += to_buffer;

    // If buffer is full, write to flash
    if (this->buffer_len_ == this->buffer_size_ && !this->write_buffer_()) {
      return OTA_RESPONSE_ERROR_WRITING_FLASH;
    }
  }

  return OTA_RESPONSE_OK;
}

bool ESP8266OTABackend::erase_sector_if_needed_() {
  if ((this->current_address_ % FLASH_SECTOR_SIZE) != 0) {
    return true;  // Not at sector boundary
  }

  App.feed_wdt();
  if (spi_flash_erase_sector(this->current_address_ / FLASH_SECTOR_SIZE) != SPI_FLASH_RESULT_OK) {
    ESP_LOGE(TAG, "Flash erase failed at 0x%08" PRIX32, this->current_address_);
    return false;
  }
  return true;
}

bool ESP8266OTABackend::flash_write_() {
  App.feed_wdt();
  if (spi_flash_write(this->current_address_, reinterpret_cast<uint32_t *>(this->buffer_.get()), this->buffer_len_) !=
      SPI_FLASH_RESULT_OK) {
    ESP_LOGE(TAG, "Flash write failed at 0x%08" PRIX32, this->current_address_);
    return false;
  }
  return true;
}

bool ESP8266OTABackend::write_buffer_() {
  if (this->buffer_len_ == 0) {
    return true;
  }

  if (!this->erase_sector_if_needed_()) {
    return false;
  }

  // Patch flash mode in first sector if needed
  // This is analogous to what esptool.py does when it receives a --flash_mode argument
  bool is_first_sector = (this->current_address_ == this->start_address_);
  uint8_t original_flash_mode = 0;
  bool patched_flash_mode = false;

  // Only patch if we have enough bytes to access flash mode offset and it's not GZIP
  if (is_first_sector && this->buffer_len_ > FLASH_MODE_OFFSET && this->buffer_[0] != GZIP_MAGIC_1) {
    // Not GZIP compressed - check and patch flash mode
    uint8_t current_flash_mode = this->get_flash_chip_mode_();
    uint8_t buffer_flash_mode = this->buffer_[FLASH_MODE_OFFSET];

    if (buffer_flash_mode != current_flash_mode) {
      original_flash_mode = buffer_flash_mode;
      this->buffer_[FLASH_MODE_OFFSET] = current_flash_mode;
      patched_flash_mode = true;
    }
  }

  if (!this->flash_write_()) {
    return false;
  }

  // Restore original flash mode for MD5 calculation
  if (patched_flash_mode) {
    this->buffer_[FLASH_MODE_OFFSET] = original_flash_mode;
  }

  // Update MD5 with original (unpatched) data
  this->md5_.add(this->buffer_.get(), this->buffer_len_);

  this->current_address_ += this->buffer_len_;
  this->buffer_len_ = 0;

  return true;
}

bool ESP8266OTABackend::write_buffer_final_() {
  // Similar to write_buffer_(), but without flash mode patching or MD5 update (for final padded write)
  if (this->buffer_len_ == 0) {
    return true;
  }

  if (!this->erase_sector_if_needed_() || !this->flash_write_()) {
    return false;
  }

  this->current_address_ += this->buffer_len_;
  this->buffer_len_ = 0;

  return true;
}

OTAResponseTypes ESP8266OTABackend::end() {
  // Write any remaining buffered data
  if (this->buffer_len_ > 0) {
    // Add actual data to MD5 before padding
    this->md5_.add(this->buffer_.get(), this->buffer_len_);

    // Pad to 4-byte alignment for flash write
    while (this->buffer_len_ % 4 != 0) {
      this->buffer_[this->buffer_len_++] = 0xFF;
    }
    if (!this->write_buffer_final_()) {
      this->abort();
      return OTA_RESPONSE_ERROR_WRITING_FLASH;
    }
  }

  // Calculate actual bytes written (exact uploaded size, excluding flash write padding)
  size_t actual_size = this->bytes_received_;

  // Check if any data was written
  if (actual_size == 0) {
    ESP_LOGE(TAG, "No data written");
    this->abort();
    return OTA_RESPONSE_ERROR_UPDATE_END;
  }

  // Verify MD5 if set (strict mode), otherwise use lenient mode
  // In lenient mode (no MD5), we accept whatever was written
  if (this->md5_set_) {
    this->md5_.calculate();
    if (!this->md5_.equals_bytes(this->expected_md5_)) {
      ESP_LOGE(TAG, "MD5 mismatch");
      this->abort();
      return OTA_RESPONSE_ERROR_MD5_MISMATCH;
    }
  }
  // The image is what was written: after an unknown size (chunked http_request sets an MD5 too) image_size_ is still
  // the whole reserved space, and the boot copy would move all of it. Matches Arduino's Update.end(true)
  this->image_size_ = actual_size;

  // Verify firmware header
  if (!this->verify_end_()) {
    this->abort();
    return OTA_RESPONSE_ERROR_UPDATE_END;
  }

  // Write eboot command to copy firmware on next boot
  eboot_command ebcmd;
  ebcmd.action = ACTION_COPY_RAW;
  ebcmd.args[0] = this->start_address_;
  ebcmd.args[1] = 0x00000;  // Destination: start of flash
  ebcmd.args[2] = this->image_size_;
  eboot_command_write(&ebcmd);

  ESP_LOGI(TAG, "OTA update staged: 0x%08" PRIX32 " -> 0x00000, size=%zu", this->start_address_, this->image_size_);

  // Clean up
  this->buffer_.reset();
  esp8266::preferences_prevent_write(false);

  this->lock_.hold_until_reboot();
  return OTA_RESPONSE_OK;
}

void ESP8266OTABackend::abort() {
  if (!this->lock_.is_held())  // refused in begin()
    return;
  this->buffer_.reset();
  this->buffer_len_ = 0;
  this->image_size_ = 0;
  this->bytes_received_ = 0;
  esp8266::preferences_prevent_write(false);
}

bool ESP8266OTABackend::verify_end_() {
  uint32_t buf;
  if (spi_flash_read(this->start_address_, &buf, 4) != SPI_FLASH_RESULT_OK) {
    ESP_LOGE(TAG, "Failed to read firmware header");
    return false;
  }

  uint8_t *bytes = reinterpret_cast<uint8_t *>(&buf);

  // Check for GZIP (compressed firmware)
  if (bytes[0] == GZIP_MAGIC_1 && bytes[1] == GZIP_MAGIC_2) {
    // GZIP compressed - can't verify further
    return true;
  }

  // Check firmware magic byte
  if (bytes[0] != FIRMWARE_MAGIC) {
    ESP_LOGE(TAG, "Invalid firmware magic: 0x%02X (expected 0x%02X)", bytes[0], FIRMWARE_MAGIC);
    return false;
  }

#ifdef USE_OTA_WITHOUT_MD5
  // No MD5: the segment tables must end exactly at the bytes received
  if (!this->md5_set_) {
    // eboot padded to 4 KB, then the app
    size_t eboot_end = this->image_end_(0);
    size_t end = eboot_end != 0 && eboot_end <= APP_START_OFFSET ? this->image_end_(APP_START_OFFSET) : 0;
    if (end != this->image_size_) {
      ESP_LOGE(TAG, "Damaged image: %zu bytes received, valid up to %zu", this->image_size_, end);
      return false;
    }
  }
#endif

#if !FLASH_MAP_SUPPORT
  // Check if new firmware's flash size fits (only when auto-detection is disabled)
  // With FLASH_MAP_SUPPORT (modern cores), flash size is auto-detected from chip
  // NOLINTNEXTLINE(readability-static-accessed-through-instance)
  uint32_t bin_flash_size = ESP.magicFlashChipSize((bytes[3] & 0xf0) >> 4);
  // NOLINTNEXTLINE(readability-static-accessed-through-instance)
  if (bin_flash_size > ESP.getFlashChipRealSize()) {
    ESP_LOGE(TAG, "Firmware flash size (%" PRIu32 ") exceeds chip size (%" PRIu32 ")", bin_flash_size,
             ESP.getFlashChipRealSize());
    return false;
  }
#endif

  return true;
}

#ifdef USE_OTA_WITHOUT_MD5
// EspClass::getSketchSize()'s walk over the staged image, plus the image checksum
size_t ESP8266OTABackend::image_end_(size_t offset) {
  image_header_t header;
  if (offset + sizeof(header) > this->image_size_ ||
      spi_flash_read(this->start_address_ + offset, reinterpret_cast<uint32_t *>(&header), sizeof(header)) !=
          SPI_FLASH_RESULT_OK ||
      header.magic != FIRMWARE_MAGIC || header.num_segments == 0 || header.num_segments > MAX_IMAGE_SEGMENTS)
    return 0;
  auto *buf = reinterpret_cast<uint32_t *>(this->buffer_.get());
  size_t chunk_max = this->buffer_size_ & ~size_t{3};
  uint8_t checksum = IMAGE_CHECKSUM_SEED;
  size_t end = offset + sizeof(header);
  for (uint8_t i = 0; i < header.num_segments; i++) {
    section_header_t section;
    if (end + sizeof(section) > this->image_size_ ||
        spi_flash_read(this->start_address_ + end, reinterpret_cast<uint32_t *>(&section), sizeof(section)) !=
            SPI_FLASH_RESULT_OK)
      return 0;
    end += sizeof(section);
    if (section.size > this->image_size_ - end)
      return 0;
    for (size_t done = 0; done < section.size;) {
      size_t chunk = std::min(section.size - done, chunk_max);
      if (spi_flash_read(this->start_address_ + end + done, buf, (chunk + 3) & ~size_t{3}) != SPI_FLASH_RESULT_OK)
        return 0;
      checksum = xor_bytes(this->buffer_.get(), chunk, checksum);
      done += chunk;
    }
    end += section.size;
  }
  // Checksum byte, then padding to 16 bytes
  end = (end + 1 + 15) & ~size_t{15};
  uint32_t tail;
  if (end > this->image_size_ ||
      spi_flash_read(this->start_address_ + end - sizeof(tail), &tail, sizeof(tail)) != SPI_FLASH_RESULT_OK)
    return 0;
  uint8_t expected = checksum;
  uint32_t crc_words[2];
  // A recorded length that matches means elf2bin wrote these words after taking the checksum
  if (offset == APP_START_OFFSET &&
      spi_flash_read(this->start_address_ + CRC_WORDS_OFFSET, crc_words, sizeof(crc_words)) == SPI_FLASH_RESULT_OK &&
      crc_words[0] == this->image_size_)
    expected = xor_bytes(reinterpret_cast<uint8_t *>(crc_words), sizeof(crc_words), checksum);
  return static_cast<uint8_t>(tail >> 24) == expected ? end : 0;
}
#endif

uint8_t ESP8266OTABackend::get_flash_chip_mode_() {
  uint32_t data;
  if (spi_flash_read(0x0000, &data, 4) != SPI_FLASH_RESULT_OK) {
    return 0;  // Default to QIO
  }
  return (reinterpret_cast<uint8_t *>(&data))[FLASH_MODE_OFFSET];
}

}  // namespace esphome::ota
#endif  // USE_ESP8266
