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

bool FileRef::valid_path_(const char *path) const {
  const size_t len = path == nullptr ? 0 : strlen(path);
  if (len == 0 || path[0] != '/' || len > this->max_path_length_) {
    ESP_LOGW(TAG, "Invalid path '%s', the limit is %u characters starting with '/'",
             path == nullptr ? LOG_STR_LITERAL("") : path, static_cast<unsigned>(this->max_path_length_));
    return false;
  }
  return true;
}

FsError FileRef::report_(const LogString *what, FsError error) const {
  if (error != FsError::FS_ERROR_NONE) {
    ESP_LOGW(TAG, "%s '%s' failed: %s", LOG_STR_ARG(what), this->get_path(),
             LOG_STR_ARG(filesystem::fs_error_to_string(error)));
  }
  return error;
}

bool FileRef::set_path(const char *path) {
  if (!this->valid_path_(path))
    return false;
  this->release_();
  // The new path may be part of the current one, from get_path()
  memmove(this->path_.get(), path, strlen(path) + 1);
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
  this->release_();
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
  return this->report_(LOG_STR("Write to"), error);
}

FsError FileRef::rename(const char *to, bool update_path) {
  if (update_path ? !this->valid_path_(to) : to == nullptr)
    return FsError::FS_ERROR_INVALID;
  this->release_();
  const FsError error = this->report_(LOG_STR("Rename of"), this->fs_->rename(this->target_(), to));
  if (error == FsError::FS_ERROR_NONE && update_path)
    this->set_path(to);
  return error;
}

FsError FileRef::copy_to(const char *to) const {
  const char *from = this->target_();
  if (from != nullptr && to != nullptr && strcmp(from, to) == 0)
    return this->report_(LOG_STR("Copy of"), FsError::FS_ERROR_INVALID);
  this->release_();
  filesystem::File src = this->open(filesystem::OPEN_READ);
  if (!src)
    return this->report_(LOG_STR("Copy of"), this->fs_->last_error());
  filesystem::File dst =
      this->fs_->open(to, filesystem::OPEN_WRITE | filesystem::OPEN_CREATE | filesystem::OPEN_TRUNCATE);
  if (!dst)
    return this->report_(LOG_STR("Copy of"), this->fs_->last_error());
  FsError error = FsError::FS_ERROR_NONE;
  uint8_t buf[COPY_BUFFER_SIZE];
  while (true) {
    const int32_t got = src.read(buf, sizeof(buf));
    if (got <= 0) {
      if (got < 0)
        error = static_cast<FsError>(got);
      break;
    }
    const int32_t written = dst.write(buf, static_cast<uint32_t>(got));
    if (written != got) {
      error = written < 0 ? static_cast<FsError>(written) : FsError::FS_ERROR_NO_SPACE;
      break;
    }
  }
  // The last data is stored when the copy is closed
  const FsError close_error = dst.close();
  if (error == FsError::FS_ERROR_NONE)
    error = close_error;
  return this->report_(LOG_STR("Copy of"), error);
}

FsError FileRef::make_directories(bool parent_only) const {
  const char *path = this->target_();
  if (path == nullptr)
    return this->report_(LOG_STR("Creating directories for"), FsError::FS_ERROR_INVALID);
  char buf[256];
  const size_t len = strlen(path);
  memcpy(buf, path, len + 1);
  // Each '/' after the first ends the name of a directory above the path
  for (size_t i = 1; i <= len; i++) {
    if (buf[i] != '/' && buf[i] != 0)
      continue;
    if (buf[i] == 0 && parent_only)
      break;
    const char end = buf[i];
    buf[i] = 0;
    FsError error = this->fs_->mkdir(buf);
    // A file of that name gives FS_ERROR_EXISTS too
    FileInfo info;
    if (error == FsError::FS_ERROR_EXISTS && (this->fs_->stat(buf, info) != FsError::FS_ERROR_NONE || !info.is_dir))
      return this->report_(LOG_STR("Creating directories for"), FsError::FS_ERROR_NOT_DIR);
    buf[i] = end;
    if (error != FsError::FS_ERROR_NONE && error != FsError::FS_ERROR_EXISTS)
      return this->report_(LOG_STR("Creating directories for"), error);
  }
  return FsError::FS_ERROR_NONE;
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
