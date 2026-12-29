#include "filesystem.h"
#include "vfs.h"

#include <utility>

#include "esphome/core/application.h"
#include "esphome/core/progmem.h"

namespace esphome::filesystem {

ESPHOME_LOG_TAG(TAG, "filesystem");

// Indexed by the negated FsError value; the last entry is the fallback
PROGMEM_STRING_TABLE(FsErrorStrings, "none", "I/O error", "no media", "not found", "already exists", "not a directory",
                     "is a directory", "no space", "too many open", "invalid argument", "no filesystem", "read only",
                     "access denied", "closed", "busy", "unknown");

const LogString *fs_error_to_string(FsError error) { return FsErrorStrings::get_log_str(-static_cast<int>(error)); }

#ifdef USE_FILESYSTEM_VFS
static constexpr TickType_t LOCK_WAIT_TICKS = pdMS_TO_TICKS(100);

void FsMutex::lock() {
  // Not limited to is_main_loop_thread(), which is false for the main task until setup() has finished
  while (xSemaphoreTakeRecursive(this->handle_, LOCK_WAIT_TICKS) != pdTRUE)
    App.feed_wdt_if_watched();
}
#endif

// File

File &File::operator=(File &&other) noexcept {
  if (this != &other) {
    this->drop_();
    this->take_(other);
  }
  return *this;
}

// The handle is detached before the close, so a log callback in the close hook can move another file into it.
void File::drop_() {
  Filesystem *fs = std::exchange(this->fs_, nullptr);
  if (fs == nullptr)
    return;
  FsError err = fs->release_file_(this->slot_, this->mount_, true);
  if (err != FsError::FS_ERROR_NONE && err != FsError::FS_ERROR_CLOSED) {
    ESP_LOGW(TAG, "Closing a file failed: %s", LOG_STR_ARG(fs_error_to_string(err)));
  }
}

void File::take_(File &other) {
  this->fs_ = std::exchange(other.fs_, nullptr);
  this->slot_ = other.slot_;
  this->mount_ = other.mount_;
}

int32_t File::read(void *buf, uint32_t len) {
  if (this->fs_ == nullptr)
    return static_cast<int32_t>(FsError::FS_ERROR_CLOSED);
  const Filesystem::Call call{this->fs_};
  if (FsError err = this->fs_->check_handle_(call, this->mount_); err != FsError::FS_ERROR_NONE)
    return static_cast<int32_t>(err);
  return this->fs_->fs_read(this->slot_, buf, len);
}

int32_t File::write(const void *buf, uint32_t len) {
  if (this->fs_ == nullptr)
    return static_cast<int32_t>(FsError::FS_ERROR_CLOSED);
  const Filesystem::Call call{this->fs_};
  if (FsError err = this->fs_->check_handle_(call, this->mount_); err != FsError::FS_ERROR_NONE)
    return static_cast<int32_t>(err);
  return this->fs_->fs_write(this->slot_, buf, len);
}

int32_t File::seek(int32_t offset, Whence whence) {
  if (this->fs_ == nullptr)
    return static_cast<int32_t>(FsError::FS_ERROR_CLOSED);
  const Filesystem::Call call{this->fs_};
  if (FsError err = this->fs_->check_handle_(call, this->mount_); err != FsError::FS_ERROR_NONE)
    return static_cast<int32_t>(err);
  return this->fs_->fs_seek(this->slot_, offset, whence);
}

int32_t File::tell() {
  if (this->fs_ == nullptr)
    return static_cast<int32_t>(FsError::FS_ERROR_CLOSED);
  const Filesystem::Call call{this->fs_};
  if (FsError err = this->fs_->check_handle_(call, this->mount_); err != FsError::FS_ERROR_NONE)
    return static_cast<int32_t>(err);
  return this->fs_->fs_tell(this->slot_);
}

int32_t File::size() {
  if (this->fs_ == nullptr)
    return static_cast<int32_t>(FsError::FS_ERROR_CLOSED);
  const Filesystem::Call call{this->fs_};
  if (FsError err = this->fs_->check_handle_(call, this->mount_); err != FsError::FS_ERROR_NONE)
    return static_cast<int32_t>(err);
  return this->fs_->fs_size(this->slot_);
}

FsError File::sync() {
  if (this->fs_ == nullptr)
    return FsError::FS_ERROR_CLOSED;
  const Filesystem::Call call{this->fs_};
  if (FsError err = this->fs_->check_handle_(call, this->mount_); err != FsError::FS_ERROR_NONE)
    return err;
  return this->fs_->fs_sync(this->slot_);
}

FsError File::truncate() {
  if (this->fs_ == nullptr)
    return FsError::FS_ERROR_CLOSED;
  const Filesystem::Call call{this->fs_};
  if (FsError err = this->fs_->check_handle_(call, this->mount_); err != FsError::FS_ERROR_NONE)
    return err;
  return this->fs_->fs_truncate(this->slot_);
}

bool File::is_open() const { return this->fs_ != nullptr && this->fs_->file_valid_(this->mount_); }

FsError File::close() {
  Filesystem *fs = std::exchange(this->fs_, nullptr);
  if (fs == nullptr)
    return FsError::FS_ERROR_NONE;
  const uint8_t slot = this->slot_;
  const uint16_t mount = this->mount_;
  FsError err = fs->release_file_(slot, mount, false);
  // A close refused as busy runs no hook, so the handle is still empty and is given back to be closed again
  if (err == FsError::FS_ERROR_BUSY)
    *this = File(fs, slot, mount);
  return err;
}

// Dir

Dir &Dir::operator=(Dir &&other) noexcept {
  if (this != &other) {
    this->drop_();
    this->take_(other);
  }
  return *this;
}

void Dir::drop_() {
  Filesystem *fs = std::exchange(this->fs_, nullptr);
  if (fs == nullptr)
    return;
  FsError err = fs->release_dir_(this->slot_, this->mount_, true);
  if (err != FsError::FS_ERROR_NONE && err != FsError::FS_ERROR_CLOSED) {
    ESP_LOGW(TAG, "Closing a directory failed: %s", LOG_STR_ARG(fs_error_to_string(err)));
  }
}

void Dir::take_(Dir &other) {
  this->fs_ = std::exchange(other.fs_, nullptr);
  this->slot_ = other.slot_;
  this->mount_ = other.mount_;
}

FsError Dir::read_next(FileInfo &info, char *name, size_t name_size) {
  if (this->fs_ == nullptr)
    return FsError::FS_ERROR_CLOSED;
  const Filesystem::Call call{this->fs_};
  if (FsError err = this->fs_->check_handle_(call, this->mount_); err != FsError::FS_ERROR_NONE)
    return err;
  if (name == nullptr || name_size == 0)
    return FsError::FS_ERROR_INVALID;
  return this->fs_->fs_read_dir(this->slot_, info, name, name_size);
}

bool Dir::is_open() const { return this->fs_ != nullptr && this->fs_->file_valid_(this->mount_); }

FsError Dir::close() {
  Filesystem *fs = std::exchange(this->fs_, nullptr);
  if (fs == nullptr)
    return FsError::FS_ERROR_NONE;
  const uint8_t slot = this->slot_;
  const uint16_t mount = this->mount_;
  FsError err = fs->release_dir_(slot, mount, false);
  if (err == FsError::FS_ERROR_BUSY)
    *this = Dir(fs, slot, mount);
  return err;
}

// Filesystem

void Filesystem::setup() {
  // busy_ is read under the lock by calls on other tasks
  const std::scoped_lock<FsMutex> lock{this->mutex_};
  FsError err = this->fs_init(this->max_files_, this->max_dirs_);
  if (err != FsError::FS_ERROR_NONE) {
    this->mark_failed(fs_error_to_string(err));
    return;
  }
#ifdef USE_FILESYSTEM_VFS
  if (this->vfs_ != nullptr && !this->vfs_->mount()) {
    this->mark_failed(LOG_STR("VFS registration failed"));
    return;
  }
#endif
  this->busy_ = false;
  if (this->device_->has_media()) {
    const Call call{this};
    this->ready_(call);
  }
}

void Filesystem::on_shutdown() {
  // Other tasks' file calls then wait until the restart instead of writing to the media while it is closed
  this->mutex_.lock();  // never unlocked
  // Later calls from the main loop, such as a log callback during teardown, get FS_ERROR_BUSY instead of mounting again
  this->busy_ = true;  // never cleared
  FsError err = this->unmount_();
  if (err != FsError::FS_ERROR_NONE) {
    ESP_LOGW(TAG, "Closing files failed: %s", LOG_STR_ARG(fs_error_to_string(err)));
  }
}

void Filesystem::dump_config() {
  ESP_LOGCONFIG(TAG,
                "  Mounted: %s\n"
                "  Max open files: %u\n"
                "  Max open directories: %u\n"
                "  Format if mount fails: %s",
                YESNO(this->mounted_), this->max_files_, this->max_dirs_, YESNO(this->format_if_mount_failed_));
  if (this->mount_error_ != FsError::FS_ERROR_NONE) {
    ESP_LOGCONFIG(TAG, "  Mount error: %s", LOG_STR_ARG(fs_error_to_string(this->mount_error_)));
  }
}

FsError Filesystem::mount() {
  const Call call{this};
  FsError err = this->check_call_(call);
  if (err == FsError::FS_ERROR_NONE) {
    this->mount_error_ = FsError::FS_ERROR_NONE;
    err = this->ready_(call);
  }
  return this->fail_(err);
}

FsError Filesystem::unmount() {
  const Call call{this};
  return call.entered() ? this->unmount_() : FsError::FS_ERROR_BUSY;
}

FsError Filesystem::unmount_() {
  if (!this->mounted_)
    return FsError::FS_ERROR_NONE;
  FsError first = FsError::FS_ERROR_NONE;
  uint8_t dropped = 0;
  // Close what is still open so buffered data reaches the media while it is there. After a media change the
  // buffers belong to the old media; writing them would damage whatever is in the slot now.
  if (this->media_current_()) {
    for (uint8_t slot = 0; slot != this->max_files_; slot++) {
      if (this->files_in_use_ & (1UL << slot)) {
        FsError err = this->fs_close(slot);
        if (first == FsError::FS_ERROR_NONE)
          first = err;
      }
    }
    for (uint8_t slot = 0; slot != this->max_dirs_; slot++) {
      if (this->dirs_in_use_ & (1U << slot)) {
        FsError err = this->fs_close_dir(slot);
        if (first == FsError::FS_ERROR_NONE)
          first = err;
      }
    }
  } else {
    dropped = __builtin_popcount(this->files_in_use_);
  }
  this->files_in_use_ = 0;
  this->dirs_in_use_ = 0;
  this->files_to_close_ = 0;
  this->dirs_to_close_ = 0;
  this->fs_unmount();
  this->mounted_ = false;
  if (dropped != 0) {
    ESP_LOGW(TAG, "Media changed with %u files open; their unwritten data is lost", dropped);
  }
  ESP_LOGD(TAG, "Unmounted");
  return first;
}

FsError Filesystem::check_call_(const Call &call) const {
  // Before setup(), or after fs_init() failed, the driver has no state to work with
  if (!this->is_ready())
    return FsError::FS_ERROR_INVALID;
  return call.entered() ? FsError::FS_ERROR_NONE : FsError::FS_ERROR_BUSY;
}

FsError Filesystem::check_handle_(const Call &call, uint16_t mount) const {
  if (!this->file_valid_(mount))
    return FsError::FS_ERROR_CLOSED;
  return call.entered() ? FsError::FS_ERROR_NONE : FsError::FS_ERROR_BUSY;
}

FsError Filesystem::ready_(const Call &call) {
  FsError err = this->check_call_(call);
  if (err != FsError::FS_ERROR_NONE || (this->mounted_ && this->media_current_()))
    return err;
  return this->mount_media_();
}

FsError Filesystem::mount_media_() {
  if (this->mounted_) {
    ESP_LOGI(TAG, "Media changed");
    this->unmount_();
  }
  if (!this->device_->has_media())
    return FsError::FS_ERROR_NO_MEDIA;
  if (this->mount_error_ != FsError::FS_ERROR_NONE && this->media_current_())
    return this->mount_error_;
  this->media_generation_ = this->device_->get_media_generation();
  FsError err = this->fs_mount();
  if (err == FsError::FS_ERROR_NO_FILESYSTEM && this->format_if_mount_failed_) {
    ESP_LOGW(TAG, "No filesystem found, formatting");
    err = this->fs_format();
    if (err != FsError::FS_ERROR_NONE)
      return this->mount_failed_(err, LOG_STR("Format"));
    err = this->fs_mount();
  }
  if (err != FsError::FS_ERROR_NONE)
    return this->mount_failed_(err, LOG_STR("Mount"));
  this->mount_error_ = FsError::FS_ERROR_NONE;
  this->mount_count_++;
  this->mounted_ = true;
  ESP_LOGD(TAG, "Mounted");
  return FsError::FS_ERROR_NONE;
}

FsError Filesystem::mount_failed_(FsError error, const LogString *step) {
  this->mount_error_ = error;
  ESP_LOGW(TAG, "%s failed: %s", LOG_STR_ARG(step), LOG_STR_ARG(fs_error_to_string(error)));
  return error;
}

File Filesystem::open(const char *path, uint8_t flags) {
  const Call call{this};
  FsError err = this->ready_(call);
  if (err != FsError::FS_ERROR_NONE) {
    this->fail_(err);
    return {};
  }
  if (path == nullptr || (flags & (OPEN_READ | OPEN_WRITE)) == 0) {
    this->fail_(FsError::FS_ERROR_INVALID);
    return {};
  }
  for (uint8_t slot = 0; slot != this->max_files_; slot++) {
    if (this->files_in_use_ & (1UL << slot))
      continue;
    err = this->fs_open(slot, path, flags);
    if (err != FsError::FS_ERROR_NONE) {
      this->fail_(err);
      return {};
    }
    this->files_in_use_ |= 1UL << slot;
    this->last_error_ = FsError::FS_ERROR_NONE;
    return {this, slot, this->mount_count_};
  }
  this->fail_(FsError::FS_ERROR_TOO_MANY_OPEN);
  return {};
}

Dir Filesystem::open_dir(const char *path) {
  const Call call{this};
  FsError err = this->ready_(call);
  if (err != FsError::FS_ERROR_NONE) {
    this->fail_(err);
    return {};
  }
  if (path == nullptr) {
    this->fail_(FsError::FS_ERROR_INVALID);
    return {};
  }
  for (uint8_t slot = 0; slot != this->max_dirs_; slot++) {
    if (this->dirs_in_use_ & (1U << slot))
      continue;
    err = this->fs_open_dir(slot, path);
    if (err != FsError::FS_ERROR_NONE) {
      this->fail_(err);
      return {};
    }
    this->dirs_in_use_ |= 1U << slot;
    this->last_error_ = FsError::FS_ERROR_NONE;
    return {this, slot, this->mount_count_};
  }
  this->fail_(FsError::FS_ERROR_TOO_MANY_OPEN);
  return {};
}

FsError Filesystem::release_file_(uint8_t slot, uint16_t mount, bool defer) {
  const Call call{this};
  // A handle from an earlier mount has no driver state left; unmount() freed its slot
  FsError err = this->check_handle_(call, mount);
  // A valid handle refused as busy means an outer call on this thread is running; its Call closes the slot
  if (err == FsError::FS_ERROR_BUSY && defer) {
    this->files_to_close_ |= 1UL << slot;
    return FsError::FS_ERROR_NONE;
  }
  if (err != FsError::FS_ERROR_NONE)
    return err;
  err = this->fs_close(slot);
  this->files_in_use_ &= ~(1UL << slot);
  return err;
}

FsError Filesystem::release_dir_(uint8_t slot, uint16_t mount, bool defer) {
  const Call call{this};
  // A handle from an earlier mount has no driver state left; unmount() freed its slot
  FsError err = this->check_handle_(call, mount);
  if (err == FsError::FS_ERROR_BUSY && defer) {
    this->dirs_to_close_ |= 1U << slot;
    return FsError::FS_ERROR_NONE;
  }
  if (err != FsError::FS_ERROR_NONE)
    return err;
  err = this->fs_close_dir(slot);
  this->dirs_in_use_ &= ~(1U << slot);
  return err;
}

void Filesystem::close_deferred_() {
  // Media that changed during the call is not written to; the next call unmounts it, which clears the masks
  if (!this->mounted_ || !this->media_current_())
    return;
  // A log callback in a close hook, refused as busy, must not change what the outer call reports
  const FsError last_error = this->last_error_;
  // A close hook can drop another handle from a log callback, which adds to the masks
  while ((this->files_to_close_ | this->dirs_to_close_) != 0) {
    if (this->files_to_close_ != 0) {
      const uint8_t slot = __builtin_ctz(this->files_to_close_);
      this->files_to_close_ &= ~(1UL << slot);
      FsError err = this->fs_close(slot);
      this->files_in_use_ &= ~(1UL << slot);
      if (err != FsError::FS_ERROR_NONE) {
        ESP_LOGW(TAG, "Closing a file failed: %s", LOG_STR_ARG(fs_error_to_string(err)));
      }
    } else {
      const uint8_t slot = __builtin_ctz(this->dirs_to_close_);
      this->dirs_to_close_ &= ~(1U << slot);
      FsError err = this->fs_close_dir(slot);
      this->dirs_in_use_ &= ~(1U << slot);
      if (err != FsError::FS_ERROR_NONE) {
        ESP_LOGW(TAG, "Closing a directory failed: %s", LOG_STR_ARG(fs_error_to_string(err)));
      }
    }
  }
  this->last_error_ = last_error;
}

FsError Filesystem::remove(const char *path) {
  const Call call{this};
  FsError err = this->ready_(call);
  if (err == FsError::FS_ERROR_NONE)
    err = path == nullptr ? FsError::FS_ERROR_INVALID : this->fs_remove(path);
  return this->fail_(err);
}

FsError Filesystem::rename(const char *from, const char *to) {
  const Call call{this};
  FsError err = this->ready_(call);
  if (err == FsError::FS_ERROR_NONE)
    err = from == nullptr || to == nullptr ? FsError::FS_ERROR_INVALID : this->fs_rename(from, to);
  return this->fail_(err);
}

FsError Filesystem::stat(const char *path, FileInfo &info) {
  const Call call{this};
  FsError err = this->ready_(call);
  if (err == FsError::FS_ERROR_NONE)
    err = path == nullptr ? FsError::FS_ERROR_INVALID : this->fs_stat(path, info);
  return this->fail_(err);
}

FsError Filesystem::mkdir(const char *path) {
  const Call call{this};
  FsError err = this->ready_(call);
  if (err == FsError::FS_ERROR_NONE)
    err = path == nullptr ? FsError::FS_ERROR_INVALID : this->fs_mkdir(path);
  return this->fail_(err);
}

FsError Filesystem::space(uint64_t &total, uint64_t &free) {
  const Call call{this};
  FsError err = this->ready_(call);
  if (err == FsError::FS_ERROR_NONE)
    err = this->fs_space(total, free);
  return this->fail_(err);
}

FsError Filesystem::format() {
  const Call call{this};
  FsError err = this->check_call_(call);
  if (err != FsError::FS_ERROR_NONE)
    return this->fail_(err);
  this->unmount_();
  err = FsError::FS_ERROR_NO_MEDIA;
  if (this->device_->has_media()) {
    err = this->fs_format();
    if (err == FsError::FS_ERROR_NONE) {
      this->mount_error_ = FsError::FS_ERROR_NONE;
      err = this->mount_media_();
    }
  }
  return this->fail_(err);
}

}  // namespace esphome::filesystem
