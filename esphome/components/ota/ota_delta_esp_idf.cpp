#ifdef USE_ESP32
#include "ota_backend_esp_idf.h"

#ifdef USE_OTA_DELTA
#include "esphome/core/application.h"
#include "esphome/core/log.h"

#include <esp_delta_ota.h>
#include <algorithm>
#include <cstring>

namespace esphome::ota {

ESPHOME_LOG_TAG(TAG, "ota");

OTAResponseTypes IDFOTABackend::begin_delta_(size_t image_size) {
  this->delta_buf_ = RAMAllocator<uint8_t>().make_unique_array_for_overwrite(2 * DELTA_IO_SIZE);
  if (!this->delta_buf_) {
    ESP_LOGE(TAG, "Delta update: no memory for the I/O buffers");
    return OTA_RESPONSE_ERROR_DELTA_PATCH;
  }
  esp_delta_ota_cfg_t cfg{};
  cfg.user_data = this;
  cfg.read_cb_with_user_data = &IDFOTABackend::delta_read_cb;
  cfg.write_cb_with_user_data = &IDFOTABackend::delta_write_cb;
  this->delta_handle_ = esp_delta_ota_init(&cfg);
  if (this->delta_handle_ == nullptr) {
    ESP_LOGE(TAG, "esp_delta_ota_init failed");
    this->delta_deinit_();
    return OTA_RESPONSE_ERROR_DELTA_PATCH;
  }
  ESP_LOGI(TAG, "Delta update: patch of %zu bytes against the running app", image_size);
  return OTA_RESPONSE_OK;
}

esp_err_t IDFOTABackend::delta_read_cb(uint8_t *buf, size_t size, int src_offset, void *user_data) {
  auto *self = static_cast<IDFOTABackend *>(user_data);
  if (src_offset < 0 || static_cast<size_t>(src_offset) > self->delta_base_->size ||
      size > self->delta_base_->size - static_cast<size_t>(src_offset))
    return ESP_ERR_INVALID_ARG;
  size_t off = src_offset;
  while (size > 0) {
    const size_t block = off - off % DELTA_IO_SIZE;
    if (block != self->delta_rbuf_start_) {
      const size_t n = std::min<size_t>(DELTA_IO_SIZE, self->delta_base_->size - block);
      esp_err_t err = esp_partition_read(self->delta_base_, block, self->delta_buf_.get(), n);
      if (err != ESP_OK) {
        ESP_LOGE(TAG, "Delta update: reading %zu bytes of the running app at 0x%zx failed (%s)", n, block,
                 esp_err_to_name(err));
        return err;
      }
      self->delta_rbuf_start_ = block;
    }
    const size_t in = off - block;
    const size_t n = std::min<size_t>(size, DELTA_IO_SIZE - in);
    memcpy(buf, self->delta_buf_.get() + in, n);
    buf += n;
    off += n;
    size -= n;
  }
  return ESP_OK;
}

esp_err_t IDFOTABackend::delta_write_cb(const uint8_t *buf, size_t size, void *user_data) {
  auto *self = static_cast<IDFOTABackend *>(user_data);
  while (size > 0) {
    const size_t n = std::min<size_t>(size, DELTA_IO_SIZE - self->delta_wlen_);
    memcpy(self->delta_buf_.get() + DELTA_IO_SIZE + self->delta_wlen_, buf, n);
    self->delta_wlen_ += n;
    buf += n;
    size -= n;
    if (self->delta_wlen_ == DELTA_IO_SIZE && self->delta_flush_() != OTA_RESPONSE_OK)
      return ESP_FAIL;
  }
  return ESP_OK;
}

OTAResponseTypes IDFOTABackend::delta_flush_() {
  if (this->delta_wlen_ == 0)
    return OTA_RESPONSE_OK;
  OTAResponseTypes result = this->write_app_(this->delta_buf_.get() + DELTA_IO_SIZE, this->delta_wlen_);
  if (result != OTA_RESPONSE_OK) {
    ESP_LOGE(TAG, "Writing the rebuilt image failed (error 0x%02X)", result);
  }
  this->delta_wlen_ = 0;
  App.feed_wdt();
  return result;
}

OTAResponseTypes IDFOTABackend::delta_write_(const uint8_t *data, size_t len) {
  size_t i = 0;
  // The OTA handle is opened once the header has checked out
  if (this->update_handle_ == 0) {
    i = std::min<size_t>(DELTA_HEADER_SIZE - this->delta_header_len_, len);
    if (this->delta_header_len_ < sizeof(this->delta_header_)) {
      memcpy(this->delta_header_ + this->delta_header_len_, data,
             std::min<size_t>(i, sizeof(this->delta_header_) - this->delta_header_len_));
    }
    this->delta_header_len_ += i;
    if (this->delta_header_len_ < DELTA_HEADER_SIZE)
      return OTA_RESPONSE_OK;
    uint32_t magic;
    memcpy(&magic, this->delta_header_, sizeof(magic));
    if (magic != 0xfccdde10) {
      ESP_LOGE(TAG, "Delta update: not an esp_delta_ota patch (magic 0x%08" PRIX32 ")", magic);
      return OTA_RESPONSE_ERROR_DELTA_PATCH;
    }
    uint8_t running[32];
    esp_err_t err = esp_partition_get_sha256(this->delta_base_, running);
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "Delta update: cannot read the running firmware's hash (%s)", esp_err_to_name(err));
      return OTA_RESPONSE_ERROR_DELTA_PATCH;
    }
    if (memcmp(running, this->delta_header_ + 4, sizeof(running)) != 0) {
      ESP_LOGE(TAG, "Delta update: the patch was made for another firmware than the one running");
      return OTA_RESPONSE_ERROR_DELTA_BASE_MISMATCH;
    }
    // Any failure past the header is a patch error, so the uploader sends the full image,
    // whose own begin() or write() reports the real reason
    if (this->begin_app_(0) != OTA_RESPONSE_OK)
      return OTA_RESPONSE_ERROR_DELTA_PATCH;
  }
  if (i < len && esp_delta_ota_feed_patch(this->delta_handle_, data + i, len - i) != ESP_OK) {
    ESP_LOGE(TAG, "Delta update: applying the patch failed");
    return OTA_RESPONSE_ERROR_DELTA_PATCH;
  }
  return OTA_RESPONSE_OK;
}

void IDFOTABackend::delta_deinit_() {
  if (this->delta_handle_ != nullptr) {
    esp_delta_ota_deinit(this->delta_handle_);
    this->delta_handle_ = nullptr;
  }
  this->delta_buf_.reset();
}

OTAResponseTypes IDFOTABackend::delta_end_() {
  const bool ok = this->update_handle_ != 0 && esp_delta_ota_finalize(this->delta_handle_) == ESP_OK &&
                  this->delta_flush_() == OTA_RESPONSE_OK;
  this->delta_deinit_();
  if (!ok) {
    ESP_LOGE(TAG, "Delta update: the patch did not complete");
    return OTA_RESPONSE_ERROR_DELTA_PATCH;
  }
  ESP_LOGI(TAG, "Delta update: rebuilt %zu bytes", this->written_);
  return OTA_RESPONSE_OK;
}

}  // namespace esphome::ota

#endif  // USE_OTA_DELTA
#endif  // USE_ESP32
