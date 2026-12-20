#include "filesystem_image.h"

#include <algorithm>
#include <cinttypes>
#include <cstring>

#include "esphome/components/runtime_image/image_decoder.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome::filesystem {

ESPHOME_LOG_TAG(TAG, "filesystem.image");

using runtime_image::ImageFormat;

// A loop pass starts no read or decode step that would take it past this time, judged by the step before; one step
// can take longer on slow media
static constexpr uint32_t PASS_BUDGET_MS = 20;
// Shortest time between two on_load_progress calls
static constexpr uint32_t PROGRESS_INTERVAL_MS = 100;

// The format, from the first bytes of the file
static ImageFormat sniff_format(const uint8_t *data, size_t len) {
  if (len >= 2 && data[0] == 'B' && data[1] == 'M')
    return runtime_image::BMP;
  if (len >= 4 && data[0] == 0x89 && data[1] == 'P' && data[2] == 'N' && data[3] == 'G')
    return runtime_image::PNG;
  if (len >= 3 && data[0] == 0xFF && data[1] == 0xD8 && data[2] == 0xFF)
    return runtime_image::JPEG;
  if (len >= 4 && memcmp(data, "qoif", 4) == 0)
    return runtime_image::QOI;
  return runtime_image::AUTO;
}

void FilesystemImage::setup() {
  // A load may have started before setup()
  if (!this->file_)
    this->disable_loop();
}

const char *FilesystemImage::update_path_() const {
#ifdef USE_FILE
  if (this->file_ref_ != nullptr) {
    const char *path = this->file_ref_->get_path();
    return path[0] == 0 ? nullptr : path;
  }
#endif
  return this->path_;
}

void FilesystemImage::update() {
  const char *path = this->update_path_();
  if (path == nullptr) {
    ESP_LOGW(TAG, "No path to load");
    return;
  }
  this->load(path);
}

void FilesystemImage::dump_config() {
  const char *path = this->update_path_();
  ESP_LOGCONFIG(TAG,
                "Filesystem image:\n"
                "  Path: %s\n"
                "  Format: %s\n"
                "  Chunk size: %" PRIu32,
                path != nullptr ? path : LOG_STR_LITERAL("none"),
                LOG_STR_ARG(runtime_image::get_format_name(this->get_format())), this->chunk_size_);
  LOG_UPDATE_INTERVAL(this);
}

bool FilesystemImage::allocate_buffer_() {
  if (this->read_buffer_ != nullptr)
    return true;
  RAMAllocator<uint8_t> allocator;
  this->read_buffer_ = allocator.allocate(this->chunk_size_);
  if (this->read_buffer_ == nullptr) {
    ESP_LOGE(TAG, "Cannot allocate a %" PRIu32 " byte read buffer", this->chunk_size_);
    return false;
  }
  this->read_buffer_size_ = this->chunk_size_;
  return true;
}

void FilesystemImage::free_buffer_() {
  RAMAllocator<uint8_t> allocator;
  allocator.deallocate(this->read_buffer_, this->read_buffer_size_);
  this->read_buffer_ = nullptr;
  this->read_buffer_size_ = 0;
}

void FilesystemImage::load(const char *path) {
  if (this->is_decoding() || this->file_) {
    ESP_LOGD(TAG, "Stopping the load in progress");
    this->cancel_();
  }
  this->file_ = this->fs_->open(path, OPEN_READ);
  if (!this->file_) {
    ESP_LOGE(TAG, "Cannot open %s: %s", path, LOG_STR_ARG(fs_error_to_string(this->fs_->last_error())));
    this->error_callback_.call();
    return;
  }
  const int32_t size = this->file_.size();
  this->unread_ = 0;
  this->end_of_file_ = false;
  if (size < 0) {
    this->fail_read_(size);
    return;
  }
  if (size == 0) {
    this->fail_(LOG_STR("File is empty"));
    return;
  }

  ImageFormat format = this->get_format();
  if (format == runtime_image::AUTO) {
    uint8_t head[16];
    const int32_t n = this->file_.read(head, sizeof(head));
    if (n < 0) {
      this->fail_read_(n);
      return;
    }
    format = sniff_format(head, n);
    if (format == runtime_image::AUTO) {
      this->fail_(LOG_STR("Unknown image format"));
      return;
    }
    const int32_t position = this->file_.seek(0);
    if (position < 0) {
      this->fail_read_(position);
      return;
    }
  }
  if (!this->begin_decode(size, format)) {
    this->fail_(LOG_STR("Cannot start the decoder"));
    return;
  }
  if (this->decoder_supports_source()) {
    const int err = this->begin_source(&this->source_);
    if (err != 0) {
      ESP_LOGE(TAG, "Decode failed: %s", runtime_image::decode_error_to_string(err));
      this->fail_(LOG_STR("Cannot start the decoder"));
      return;
    }
    this->reading_source_ = true;
  } else if (!this->allocate_buffer_()) {
    // Only decoders that are fed data need the chunk buffer
    this->fail_(LOG_STR("Out of memory"));
    return;
  }
  ESP_LOGD(TAG, "Loading %s, %s, %" PRId32 " bytes", path, LOG_STR_ARG(runtime_image::get_format_name(format)), size);
  this->file_size_ = size;
  this->start_time_ = millis();
  this->last_progress_time_ = this->start_time_;
  this->progress_callback_.call(0.0f, 0);
  this->enable_loop();
}

void FilesystemImage::loop() {
  const uint32_t start = App.get_loop_component_start_time();
  uint32_t step_start = millis();
  while (this->step_()) {
    // Start another step only when one as long as the last would still end within the budget
    const uint32_t now = millis();
    if ((now - start) + (now - step_start) >= PASS_BUDGET_MS)
      break;
    step_start = now;
  }
  if (this->file_)
    this->report_progress_(start);
}

void FilesystemImage::report_progress_(uint32_t now) {
  if (now - this->last_progress_time_ < PROGRESS_INTERVAL_MS)
    return;
  const int32_t position = this->file_.tell();
  if (position < 0)
    return;
  this->last_progress_time_ = now;
  // Bytes still in the chunk buffer have been read but not decoded; a decoder reading the file itself reads ahead
  const size_t used = this->reading_source_ ? position : position - this->unread_;
  // 100% is reported by finish_()
  this->progress_callback_.call(clamp_at_most(used * 100.0f / this->file_size_, 99.0f), used);
}

bool FilesystemImage::step_() {
  if (!this->is_decoding() || !this->file_) {
    // The media was removed or changed, or the decoder was reset from outside
    this->fail_(LOG_STR("Load interrupted"));
    return false;
  }
  if (this->reading_source_) {
    const int result = this->decode_step();
    if (result == runtime_image::DECODE_STEP_MORE)
      return true;
    if (result == runtime_image::DECODE_STEP_DONE) {
      this->finish_();
    } else if (result == runtime_image::DECODE_STEP_NEED_DATA) {
      // A file has all its bytes there, so it is shorter than its size said
      this->fail_(LOG_STR("File ended before the image was complete"));
    } else {
      ESP_LOGE(TAG, "Decode failed: %s", runtime_image::decode_error_to_string(result));
      this->fail_(LOG_STR("Decode failed"));
    }
    return false;
  }
  if (!this->end_of_file_ && this->unread_ < this->read_buffer_size_) {
    const size_t want = std::min<size_t>(this->read_buffer_size_ - this->unread_, this->chunk_size_);
    const int32_t n = this->file_.read(this->read_buffer_ + this->unread_, want);
    if (n < 0) {
      this->fail_read_(n);
      return false;
    }
    this->end_of_file_ = n == 0;
    this->unread_ += n;
  }

  int consumed = 0;
  if (this->unread_ != 0) {
    consumed = this->feed_data(this->read_buffer_, this->unread_);
    if (consumed < 0) {
      ESP_LOGE(TAG, "Decode failed: %s", runtime_image::decode_error_to_string(consumed));
      this->fail_(LOG_STR("Decode failed"));
      return false;
    }
    this->unread_ -= consumed;
    if (consumed != 0 && this->unread_ != 0)
      memmove(this->read_buffer_, this->read_buffer_ + consumed, this->unread_);
  }

  if (this->is_decode_finished()) {
    this->finish_();
    return false;
  }
  if (consumed != 0)
    return true;
  if (this->end_of_file_) {
    this->fail_(LOG_STR("File ended before the image was complete"));
    return false;
  }
  if (this->unread_ == this->read_buffer_size_) {
    this->fail_(LOG_STR("Image data does not fit the read buffer; increase chunk_size"));
    return false;
  }
  return true;
}

void FilesystemImage::finish_() {
  this->end_decode();
  this->stop_();
  ESP_LOGD(TAG, "Image loaded in %" PRIu32 " ms", millis() - this->start_time_);
  // Last, so a callback can start the next load
  this->progress_callback_.call(100.0f, this->file_size_);
  this->finished_callback_.call();
}

void FilesystemImage::fail_(const LogString *reason) {
  ESP_LOGE(TAG, "Image load failed: %s", LOG_STR_ARG(reason));
  this->cancel_();
  this->error_callback_.call();
}

void FilesystemImage::cancel_() {
  if (this->is_decoding())
    this->abort_decode();
  this->stop_();
}

void FilesystemImage::fail_read_(int32_t error) {
  ESP_LOGE(TAG, "Read failed: %s", LOG_STR_ARG(fs_error_to_string(static_cast<FsError>(error))));
  this->fail_(LOG_STR("Read failed"));
}

void FilesystemImage::stop_() {
  this->file_.close();
  this->unread_ = 0;
  this->reading_source_ = false;
  this->disable_loop();
}

void FilesystemImage::release() {
  this->stop_();
  this->free_buffer_();
  RuntimeImage::release();
}

}  // namespace esphome::filesystem
