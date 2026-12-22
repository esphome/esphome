#include "esphome/core/defines.h"

#ifdef USE_NRF52_OTA_BACKEND
#include "ota_backend_zephyr.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#include <zephyr/storage/flash_map.h>

#include <cstring>

namespace esphome::ota {

ESPHOME_LOG_TAG(TAG, "ota");

namespace {

// Must match stage2/stage2.c and nrf52/const.py.
static constexpr uint32_t UPDATE_META_MAGIC = 0x3241544FU;
static constexpr size_t OTA_SLOT_SIZE = 0x00073000U;
static constexpr size_t OTA_META_SIZE = 0x00001000U;
static constexpr size_t FLASH_PAGE_SIZE = 0x00001000U;
static constexpr size_t WRITE_BUFFER_SIZE = 256;

static constexpr uint8_t SLOT1_PARTITION_ID = DT_FIXED_PARTITION_ID(DT_NODELABEL(esphome_slot1_partition));
static constexpr uint8_t META_PARTITION_ID = DT_FIXED_PARTITION_ID(DT_NODELABEL(esphome_update_meta_partition));

uint32_t crc32_update(uint32_t crc, const uint8_t *data, size_t len) {
  for (size_t i = 0; i < len; i++) {
    crc ^= data[i];
    for (uint8_t bit = 0; bit < 8; bit++) {
      crc = (crc >> 1) ^ (0xEDB88320U & (0U - (crc & 1U)));
    }
  }
  return crc;
}

uint32_t rotate_left(uint32_t value, uint8_t bits) { return (value << bits) | (value >> (32 - bits)); }

static constexpr uint32_t MD5_K[64] = {
    0xD76AA478U, 0xE8C7B756U, 0x242070DBU, 0xC1BDCEEEU, 0xF57C0FAFU, 0x4787C62AU, 0xA8304613U, 0xFD469501U,
    0x698098D8U, 0x8B44F7AFU, 0xFFFF5BB1U, 0x895CD7BEU, 0x6B901122U, 0xFD987193U, 0xA679438EU, 0x49B40821U,
    0xF61E2562U, 0xC040B340U, 0x265E5A51U, 0xE9B6C7AAU, 0xD62F105DU, 0x02441453U, 0xD8A1E681U, 0xE7D3FBC8U,
    0x21E1CDE6U, 0xC33707D6U, 0xF4D50D87U, 0x455A14EDU, 0xA9E3E905U, 0xFCEFA3F8U, 0x676F02D9U, 0x8D2A4C8AU,
    0xFFFA3942U, 0x8771F681U, 0x6D9D6122U, 0xFDE5380CU, 0xA4BEEA44U, 0x4BDECFA9U, 0xF6BB4B60U, 0xBEBFBC70U,
    0x289B7EC6U, 0xEAA127FAU, 0xD4EF3085U, 0x04881D05U, 0xD9D4D039U, 0xE6DB99E5U, 0x1FA27CF8U, 0xC4AC5665U,
    0xF4292244U, 0x432AFF97U, 0xAB9423A7U, 0xFC93A039U, 0x655B59C3U, 0x8F0CCC92U, 0xFFEFF47DU, 0x85845DD1U,
    0x6FA87E4FU, 0xFE2CE6E0U, 0xA3014314U, 0x4E0811A1U, 0xF7537E82U, 0xBD3AF235U, 0x2AD7D2BBU, 0xEB86D391U};

static constexpr uint8_t MD5_S[64] = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
                                      5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20,
                                      4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
                                      6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};

void md5_transform(uint32_t state[4], const uint8_t block[64]) {
  uint32_t m[16];
  for (uint8_t i = 0; i < 16; i++) {
    m[i] = static_cast<uint32_t>(block[i * 4]) | (static_cast<uint32_t>(block[i * 4 + 1]) << 8) |
           (static_cast<uint32_t>(block[i * 4 + 2]) << 16) | (static_cast<uint32_t>(block[i * 4 + 3]) << 24);
  }

  uint32_t a = state[0];
  uint32_t b = state[1];
  uint32_t c = state[2];
  uint32_t d = state[3];
  for (uint8_t i = 0; i < 64; i++) {
    uint32_t f;
    uint8_t g;
    if (i < 16) {
      f = (b & c) | (~b & d);
      g = i;
    } else if (i < 32) {
      f = (d & b) | (~d & c);
      g = static_cast<uint8_t>((5 * i + 1) & 15);
    } else if (i < 48) {
      f = b ^ c ^ d;
      g = static_cast<uint8_t>((3 * i + 5) & 15);
    } else {
      f = c ^ (b | ~d);
      g = static_cast<uint8_t>((7 * i) & 15);
    }
    const uint32_t next_d = d;
    d = c;
    c = b;
    b = b + rotate_left(a + f + MD5_K[i] + m[g], MD5_S[i]);
    a = next_d;
  }
  state[0] += a;
  state[1] += b;
  state[2] += c;
  state[3] += d;
}

size_t align_up(size_t value, size_t alignment) { return (value + alignment - 1) & ~(alignment - 1); }

}  // namespace

std::unique_ptr<ZephyrOTABackend> make_ota_backend() { return make_unique<ZephyrOTABackend>(); }

void ZephyrOTABackend::reset_state_() {
  this->buffer_len_ = 0;
  this->write_offset_ = 0;
  this->total_size_ = 0;
  this->max_size_ = 0;
  this->crc_ = 0xFFFFFFFFU;
  this->md5_set_ = false;
  this->md5_valid_ = true;
  this->active_ = false;
}

void ZephyrOTABackend::close_areas_() {
  if (this->slot1_area_ != nullptr) {
    flash_area_close(this->slot1_area_);
    this->slot1_area_ = nullptr;
  }
  if (this->meta_area_ != nullptr) {
    flash_area_close(this->meta_area_);
    this->meta_area_ = nullptr;
  }
}

void ZephyrOTABackend::md5_init_() {
  this->md5_.state[0] = 0x67452301U;
  this->md5_.state[1] = 0xEFCDAB89U;
  this->md5_.state[2] = 0x98BADCFEU;
  this->md5_.state[3] = 0x10325476U;
  this->md5_.total_bytes = 0;
  this->md5_.buffer_len = 0;
}

void ZephyrOTABackend::md5_update_(const uint8_t *data, size_t len) {
  this->md5_.total_bytes += len;
  while (len > 0) {
    const size_t space = sizeof(this->md5_.buffer) - this->md5_.buffer_len;
    const size_t chunk = len < space ? len : space;
    std::memcpy(this->md5_.buffer + this->md5_.buffer_len, data, chunk);
    this->md5_.buffer_len += chunk;
    data += chunk;
    len -= chunk;
    if (this->md5_.buffer_len == sizeof(this->md5_.buffer)) {
      md5_transform(this->md5_.state, this->md5_.buffer);
      this->md5_.buffer_len = 0;
    }
  }
}

void ZephyrOTABackend::md5_final_(uint8_t digest[16]) {
  const uint64_t bit_length = this->md5_.total_bytes * 8U;
  const size_t pad_len = this->md5_.buffer_len < 56 ? 56 - this->md5_.buffer_len : 120 - this->md5_.buffer_len;
  uint8_t padding[64] = {};
  padding[0] = 0x80;
  if (pad_len > 1) {
    this->md5_update_(padding, pad_len);
  } else {
    this->md5_update_(padding, 1);
  }
  uint8_t length_bytes[8];
  for (uint8_t i = 0; i < 8; i++) {
    length_bytes[i] = static_cast<uint8_t>(bit_length >> (i * 8));
  }
  this->md5_update_(length_bytes, sizeof(length_bytes));
  for (uint8_t i = 0; i < 4; i++) {
    digest[i * 4] = static_cast<uint8_t>(this->md5_.state[i]);
    digest[i * 4 + 1] = static_cast<uint8_t>(this->md5_.state[i] >> 8);
    digest[i * 4 + 2] = static_cast<uint8_t>(this->md5_.state[i] >> 16);
    digest[i * 4 + 3] = static_cast<uint8_t>(this->md5_.state[i] >> 24);
  }
}

bool ZephyrOTABackend::flush_buffer_() {
  if (this->buffer_len_ == 0)
    return true;
  if (this->slot1_area_ == nullptr || this->buffer_len_ != align_up(this->buffer_len_, 4)) {
    return false;
  }
  if (flash_area_write(this->slot1_area_, static_cast<off_t>(this->write_offset_), this->buffer_, this->buffer_len_) !=
      0) {
    ESP_LOGE(TAG, "Failed to write OTA image at offset %zu", this->write_offset_);
    return false;
  }
  this->write_offset_ += this->buffer_len_;
  this->buffer_len_ = 0;
  return true;
}

OTAResponseTypes ZephyrOTABackend::begin(size_t image_size, OTAType ota_type) {
  if (!this->lock_.try_acquire())
    return OTA_RESPONSE_ERROR_UPDATE_BUSY;
  if (ota_type != OTA_TYPE_UPDATE_APP) {
    this->lock_.release();
    return OTA_RESPONSE_ERROR_UNSUPPORTED_OTA_TYPE;
  }

  this->reset_state_();
  if (flash_area_open(SLOT1_PARTITION_ID, &this->slot1_area_) != 0 ||
      flash_area_open(META_PARTITION_ID, &this->meta_area_) != 0) {
    ESP_LOGE(TAG, "Failed to open OTA flash partitions");
    this->close_areas_();
    this->lock_.release();
    return OTA_RESPONSE_ERROR_UPDATE_PREPARE;
  }
  if (this->meta_area_->fa_size < OTA_META_SIZE || this->slot1_area_->fa_size == 0) {
    ESP_LOGE(TAG, "OTA flash partitions are too small");
    this->close_areas_();
    this->lock_.release();
    return OTA_RESPONSE_ERROR_UPDATE_PREPARE;
  }

  this->max_size_ = this->slot1_area_->fa_size < OTA_SLOT_SIZE ? this->slot1_area_->fa_size : OTA_SLOT_SIZE;
  if (image_size > this->max_size_) {
    ESP_LOGE(TAG, "OTA image size %zu exceeds slot size %zu", image_size, this->max_size_);
    this->close_areas_();
    this->lock_.release();
    return OTA_RESPONSE_ERROR_UPDATE_PREPARE;
  }

  // 0 means the size is unknown (web_server OTA); erase the whole slot and
  // write the actual image size into the metadata in end().
  const size_t erase_size = image_size == 0 ? this->max_size_ : align_up(image_size, FLASH_PAGE_SIZE);
  if (erase_size > this->max_size_) {
    ESP_LOGE(TAG, "OTA image erase size %zu exceeds slot size %zu", erase_size, this->max_size_);
    this->close_areas_();
    this->lock_.release();
    return OTA_RESPONSE_ERROR_UPDATE_PREPARE;
  }
  for (size_t offset = 0; offset < erase_size; offset += FLASH_PAGE_SIZE) {
    if (flash_area_erase(this->slot1_area_, static_cast<off_t>(offset), FLASH_PAGE_SIZE) != 0) {
      ESP_LOGE(TAG, "Failed to erase OTA slot at offset %zu", offset);
      this->close_areas_();
      this->lock_.release();
      return OTA_RESPONSE_ERROR_UPDATE_PREPARE;
    }
    arch_feed_wdt();
  }
  if (flash_area_erase(this->meta_area_, 0, OTA_META_SIZE) != 0) {
    ESP_LOGE(TAG, "Failed to erase OTA metadata");
    this->close_areas_();
    this->lock_.release();
    return OTA_RESPONSE_ERROR_UPDATE_PREPARE;
  }

  this->md5_init_();
  this->active_ = true;
  return OTA_RESPONSE_OK;
}

void ZephyrOTABackend::set_update_md5(const char *md5) {
  this->md5_set_ = true;
  this->md5_valid_ = md5 != nullptr && parse_hex(md5, this->expected_md5_, sizeof(this->expected_md5_));
}

OTAResponseTypes ZephyrOTABackend::write(uint8_t *data, size_t len) {
  if (!this->active_)
    return OTA_RESPONSE_ERROR_UPDATE_PREPARE;
  if (len == 0)
    return OTA_RESPONSE_OK;
  if (this->total_size_ + len > this->max_size_) {
    ESP_LOGE(TAG, "OTA image exceeds slot size %zu", this->max_size_);
    return OTA_RESPONSE_ERROR_WRITING_FLASH;
  }

  this->md5_update_(data, len);
  this->crc_ = crc32_update(this->crc_, data, len);
  this->total_size_ += len;

  while (len > 0) {
    const size_t space = WRITE_BUFFER_SIZE - this->buffer_len_;
    const size_t chunk = len < space ? len : space;
    std::memcpy(this->buffer_ + this->buffer_len_, data, chunk);
    this->buffer_len_ += chunk;
    data += chunk;
    len -= chunk;
    if (this->buffer_len_ == WRITE_BUFFER_SIZE && !this->flush_buffer_())
      return OTA_RESPONSE_ERROR_WRITING_FLASH;
  }
  return OTA_RESPONSE_OK;
}

OTAResponseTypes ZephyrOTABackend::end() {
  if (!this->active_ || this->total_size_ == 0)
    return OTA_RESPONSE_ERROR_UPDATE_END;

  if (this->md5_set_) {
    uint8_t digest[16];
    this->md5_final_(digest);
    if (!this->md5_valid_ || std::memcmp(digest, this->expected_md5_, sizeof(digest)) != 0) {
      ESP_LOGE(TAG, "OTA MD5 mismatch");
      return OTA_RESPONSE_ERROR_MD5_MISMATCH;
    }
  }

  const size_t padded_size = align_up(this->total_size_, 4);
  if (padded_size > this->max_size_)
    return OTA_RESPONSE_ERROR_UPDATE_END;

  uint32_t crc = this->crc_;
  const size_t padding = padded_size - this->total_size_;
  for (size_t i = 0; i < padding; i++) {
    const uint8_t pad_byte = 0xFF;
    crc = crc32_update(crc, &pad_byte, 1);
    if (this->buffer_len_ == WRITE_BUFFER_SIZE && !this->flush_buffer_())
      return OTA_RESPONSE_ERROR_WRITING_FLASH;
    this->buffer_[this->buffer_len_++] = pad_byte;
  }
  if (!this->flush_buffer_())
    return OTA_RESPONSE_ERROR_WRITING_FLASH;

  // Keep the magic word last so power loss before it leaves the metadata
  // invalid and the old application boots.
  uint32_t meta[4] = {static_cast<uint32_t>(padded_size), crc ^ 0xFFFFFFFFU, 0U, UPDATE_META_MAGIC};
  if (flash_area_write(this->meta_area_, 0, meta, 3 * sizeof(uint32_t)) != 0 ||
      flash_area_write(this->meta_area_, 3 * sizeof(uint32_t), &meta[3], sizeof(uint32_t)) != 0) {
    ESP_LOGE(TAG, "Failed to write OTA metadata");
    return OTA_RESPONSE_ERROR_UPDATE_END;
  }

  this->close_areas_();
  this->active_ = false;
  this->lock_.hold_until_reboot();
  return OTA_RESPONSE_OK;
}

void ZephyrOTABackend::abort() {
  this->close_areas_();
  this->reset_state_();
  this->lock_.release();
}

}  // namespace esphome::ota
#endif  // USE_NRF52_OTA_BACKEND
