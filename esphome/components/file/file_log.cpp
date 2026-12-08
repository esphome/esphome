#include "file_log.h"
#ifdef USE_FILE_LOG

#include <cinttypes>
#include <cstdio>
#include <cstring>

#include "esphome/components/logger/logger.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome::file {

ESPHOME_LOG_TAG(TAG, "file.log");

static constexpr uint32_t SYNC_INTERVAL_MS = 1000;
static constexpr char SECRET_BEGIN[] = ESPHOME_LOG_SECRET_BEGIN;
static constexpr char SECRET_END[] = ESPHOME_LOG_SECRET_END;
static constexpr size_t SECRET_BEGIN_LEN = sizeof(SECRET_BEGIN) - 1;
static constexpr size_t SECRET_END_LEN = sizeof(SECRET_END) - 1;
static constexpr char REDACTED[] = "[redacted]";
// The suffix of the previous log file, kept when the log reaches max_size
static constexpr char OLD_SUFFIX[] = ".1";

static bool at_marker(const char *text, size_t remaining, const char *marker, size_t marker_len) {
  return remaining >= marker_len && memcmp(text, marker, marker_len) == 0;
}

void LogLineWriter::append(const char *data, size_t len) {
  while (len != 0) {
    if (this->pos_ == sizeof(this->buf_))
      this->flush_();
    const size_t count = std::min(len, sizeof(this->buf_) - this->pos_);
    memcpy(this->buf_ + this->pos_, data, count);
    this->pos_ += count;
    data += count;
    len -= count;
  }
}

void LogLineWriter::append_message(const char *message, size_t len) {
  size_t i = 0;
  while (i < len) {
    const char *escape = static_cast<const char *>(memchr(message + i, '\033', len - i));
    const size_t run = escape == nullptr ? len - i : static_cast<size_t>(escape - (message + i));
    this->append(message + i, run);
    i += run;
    if (i == len)
      break;
    if (at_marker(message + i, len - i, SECRET_BEGIN, SECRET_BEGIN_LEN)) {
      this->append(REDACTED, sizeof(REDACTED) - 1);
      i += SECRET_BEGIN_LEN;
      while (i < len && !at_marker(message + i, len - i, SECRET_END, SECRET_END_LEN))
        i++;
      i += std::min(SECRET_END_LEN, len - i);
      continue;
    }
    // A control sequence is ESC [ parameters, ended by a byte from '@' to '~'
    i++;
    if (i < len && message[i] == '[') {
      i++;
      while (i < len && (message[i] < '@' || message[i] > '~'))
        i++;
      if (i < len)
        i++;
    }
  }
}

void LogLineWriter::flush_() {
  if (this->pos_ != 0 && this->written_ >= 0) {
    const int32_t written = this->file_.write(this->buf_, this->pos_);
    this->written_ = written == static_cast<int32_t>(this->pos_) ? this->written_ + written : -1;
  }
  this->pos_ = 0;
}

int32_t LogLineWriter::finish() {
  this->flush_();
  return this->written_;
}

void FileLog::setup() {
  logger::global_logger->add_log_callback(
      this, [](void *self, uint8_t level, const char *tag, const char *message, size_t len) {
        static_cast<FileLog *>(self)->on_log(level, tag, message, len);
      });
  this->set_interval(SYNC_INTERVAL_MS, [this]() { this->sync(); });
}

void FileLog::dump_config() {
  ESP_LOGCONFIG(TAG,
                "Log file:\n"
                "  Path: %s\n"
                "  Level: %s",
                this->file_->get_path(), LOG_STR_ARG(logger::LogLevelStrings::get_log_str(this->level_)));
  if (this->max_size_ != 0) {
    ESP_LOGCONFIG(TAG, "  Max size: %" PRIu32 " bytes", this->max_size_);
  }
}

void FileLog::on_shutdown() { this->log_.close(); }

void FileLog::sync() {
  if (this->unsynced_ && this->log_ && this->log_.sync() == filesystem::FsError::FS_ERROR_NONE)
    this->unsynced_ = false;
}

// Logs from this component are dropped by the logger while a line is written, so failures here are silent
void FileLog::on_log(uint8_t level, const char *tag, const char *message, size_t len) {
  if (level > this->level_)
    return;
  if (this->log_ && this->path_changes_ != this->file_->get_path_changes())
    this->log_.close();
  if (!this->log_ && !this->open_())
    return;
  if (this->max_size_ != 0 && this->size_ >= this->max_size_) {
    this->rotate_();
    if (!this->log_ && !this->open_())
      return;
  }
  char stamp[32];
  LogLineWriter writer(this->log_);
  writer.append(stamp, this->write_timestamp_(stamp, sizeof(stamp)));
  writer.append_message(message, len);
  writer.append("\n", 1);
  const int32_t written = writer.finish();
  if (written < 0) {
    // Opened again for the next line, after the media came back or space was freed
    this->log_.close();
    return;
  }
  this->size_ += static_cast<uint32_t>(written);
  this->unsynced_ = true;
}

bool FileLog::open_() {
  static constexpr uint8_t FLAGS = filesystem::OPEN_WRITE | filesystem::OPEN_CREATE | filesystem::OPEN_APPEND;
  this->log_ = this->file_->open(FLAGS);
  if (!this->log_ && this->file_->get_filesystem()->last_error() == filesystem::FsError::FS_ERROR_NOT_FOUND &&
      this->file_->make_directories(true) == filesystem::FsError::FS_ERROR_NONE)
    this->log_ = this->file_->open(FLAGS);
  if (!this->log_)
    return false;
  this->path_changes_ = this->file_->get_path_changes();
  const int32_t size = this->log_.size();
  this->size_ = size < 0 ? 0 : static_cast<uint32_t>(size);
  return true;
}

void FileLog::rotate_() {
  this->log_.close();
  this->unsynced_ = false;
  const char *path = this->file_->get_path();
  // The longest path is 255 bytes, so the old name fits on the stack
  char old_path[256 + sizeof(OLD_SUFFIX)];
  snprintf(old_path, sizeof(old_path), "%s%s", path, OLD_SUFFIX);
  filesystem::Filesystem *fs = this->file_->get_filesystem();
  fs->remove(old_path);
  if (fs->rename(path, old_path) != filesystem::FsError::FS_ERROR_NONE) {
    // Start again in the same file rather than let it grow without limit
    this->file_->write(nullptr, 0, false);
  }
}

size_t FileLog::write_timestamp_(char *buf, size_t size) {
#ifdef USE_TIME
  if (this->time_ != nullptr) {
    ESPTime now = this->time_->now();
    if (now.is_valid())
      return now.strftime(buf, size, "%Y-%m-%d %H:%M:%S ");
  }
#endif
  // Before the time is known, the uptime in seconds
  const uint32_t ms = millis();
  const int len = snprintf(buf, size, "%" PRIu32 ".%03" PRIu32 " ", ms / 1000, ms % 1000);
  return len < 0 ? 0 : std::min(static_cast<size_t>(len), size - 1);
}

}  // namespace esphome::file

#endif  // USE_FILE_LOG
