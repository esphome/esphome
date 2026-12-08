#include "file_ref.h"
#ifdef USE_FILE

#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "esphome/core/log.h"

namespace esphome::file {

ESPHOME_LOG_TAG(TAG, "file");

using filesystem::FileInfo;
using filesystem::FsError;

FileRef::FileRef(filesystem::Filesystem *fs, size_t max_path_length, const char *path)
    : fs_(fs), path_(std::make_unique<char[]>(max_path_length + 1)), max_path_length_(max_path_length) {
  if (path != nullptr)
    this->set_path(path);
}

bool FileRef::set_path(const char *path) {
  const size_t len = path == nullptr ? 0 : strlen(path);
  if (len == 0 || path[0] != '/' || len > this->max_path_length_) {
    ESP_LOGW(TAG, "Invalid path '%s', the limit is %u characters starting with '/'",
             path == nullptr ? LOG_STR_LITERAL("") : path, static_cast<unsigned>(this->max_path_length_));
    return false;
  }
  // The new path may be part of the current one, from get_path()
  memmove(this->path_.get(), path, len + 1);
  return true;
}

FsError FileRef::stat(FileInfo &info) const { return this->fs_->stat(this->target_(), info); }

bool FileRef::exists() const {
  FileInfo info;
  return this->stat(info) == FsError::FS_ERROR_NONE;
}

bool FileRef::is_file() const {
  FileInfo info;
  return this->stat(info) == FsError::FS_ERROR_NONE && !info.is_dir;
}

bool FileRef::is_directory() const {
  FileInfo info;
  return this->stat(info) == FsError::FS_ERROR_NONE && info.is_dir;
}

uint32_t FileRef::get_size() const {
  FileInfo info;
  return this->stat(info) == FsError::FS_ERROR_NONE ? info.size : 0;
}

FsError FileRef::write(const void *data, size_t len, bool append) const {
  filesystem::File file = this->open(filesystem::OPEN_WRITE | filesystem::OPEN_CREATE |
                                     (append ? filesystem::OPEN_APPEND : filesystem::OPEN_TRUNCATE));
  FsError error = FsError::FS_ERROR_NONE;
  if (!file) {
    error = this->fs_->last_error();
  } else {
    if (len != 0) {
      const int32_t written = file.write(data, len);
      if (written < 0) {
        error = static_cast<FsError>(written);
      } else if (static_cast<size_t>(written) != len) {
        error = FsError::FS_ERROR_NO_SPACE;
      }
    }
    // The last data is stored when the file is closed
    const FsError close_error = file.close();
    if (error == FsError::FS_ERROR_NONE)
      error = close_error;
  }
  if (error != FsError::FS_ERROR_NONE) {
    ESP_LOGW(TAG, "Write to '%s' failed: %s", this->get_path(), LOG_STR_ARG(filesystem::fs_error_to_string(error)));
  }
  return error;
}

FsError FileRef::write_printf(bool append, const char *format, ...) const {
  char buf[FORMAT_BUFFER_SIZE];
  va_list args;
  va_start(args, format);
  const int len = vsnprintf(buf, sizeof(buf), format, args);
  va_end(args);
  if (len < 0) {
    ESP_LOGW(TAG, "Bad format for '%s'", this->get_path());
    return FsError::FS_ERROR_INVALID;
  }
  size_t count = static_cast<size_t>(len);
  if (count >= sizeof(buf)) {
    ESP_LOGW(TAG, "Text for '%s' cut to %u bytes", this->get_path(), static_cast<unsigned>(sizeof(buf) - 1));
    count = sizeof(buf) - 1;
  }
  return this->write(buf, count, append);
}

ESPTime FileRef::get_modified() const {
  FileInfo info;
  if (this->stat(info) != FsError::FS_ERROR_NONE || info.mtime == 0)
    return ESPTime{};
  return ESPTime::from_epoch_local(info.mtime);
}

}  // namespace esphome::file

#endif  // USE_FILE
