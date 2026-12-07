#pragma once

#include "esphome/core/defines.h"

#ifdef USE_FILESYSTEM_VFS

#include "esphome/core/helpers.h"
#include "filesystem.h"

#include <cstdint>
#include <span>

#include <dirent.h>
#include <sys/stat.h>

namespace esphome::filesystem {

/// Makes a Filesystem usable through the C library (open(), stat(), opendir() and so on) below a mount point,
/// for code that does its own file I/O, on any task.
///
/// Every call holds the filesystem's mutex(), as do the filesystem's own calls.
///
/// A component on the main loop that uses the filesystem waits while another task's call runs, and a long call
/// (a large write, or the first space() on a big card) stalls the main loop for that time. Copying data and FatFs
/// keep the CPU busy during a transfer; only waits for the card let other tasks run. So a task that does much file
/// I/O should run at priority 1, the main loop's own, so the two share the CPU, or on core 0, since the main loop
/// runs on core 1 on chips with two cores. At a higher priority on the main loop's core it can hold off the loop
/// for the whole transfer.
class Vfs {
 public:
  struct OpenDir {
    DIR dir;  // must be first: ESP-IDF fills in its header
    Dir handle;
    struct dirent entry;
  };

  Vfs(Filesystem *fs, const char *base_path) : fs_(fs), base_path_(base_path) {}

  /// The descriptor pools, in static storage from code generation
  void set_pools(std::span<File> files, std::span<OpenDir> dirs) {
    this->files_.init(files);
    this->dirs_.init(dirs);
  }

  /// Register with ESP-IDF's VFS. Returns false on error.
  bool mount();

  /// Wait until the filesystem has mounted, e.g. while the card starts. Returns false on timeout.
  /// On the main loop it does not wait, since the device needs the loop to start.
  bool wait_ready(uint32_t timeout_ms);

  const char *get_base_path() const { return this->base_path_; }

 protected:
  File *get_file_(int fd);
  int remove_(const char *path, bool dir);
  /// The filesystem mutex for one hook, or no lock when this task holds the device and the hook must fail
  std::unique_lock<FsMutex> lock_();

  // The VFS hooks, called with this object as the context
  static int vfs_open(void *ctx, const char *path, int flags, int mode);
  static ssize_t vfs_read(void *ctx, int fd, void *dst, size_t size);
  static ssize_t vfs_write(void *ctx, int fd, const void *data, size_t size);
  static off_t vfs_lseek(void *ctx, int fd, off_t offset, int mode);
  static int vfs_close(void *ctx, int fd);
  static int vfs_fstat(void *ctx, int fd, struct stat *st);
  static int vfs_fsync(void *ctx, int fd);
  static int vfs_ftruncate(void *ctx, int fd, off_t length);
  static int vfs_stat(void *ctx, const char *path, struct stat *st);
  static int vfs_access(void *ctx, const char *path, int amode);
  static int vfs_unlink(void *ctx, const char *path);
  static int vfs_rmdir(void *ctx, const char *path);
  static int vfs_rename(void *ctx, const char *from, const char *to);
  static int vfs_mkdir(void *ctx, const char *path, mode_t mode);
  static DIR *vfs_opendir(void *ctx, const char *path);
  static struct dirent *vfs_readdir(void *ctx, DIR *pdir);
  static int vfs_closedir(void *ctx, DIR *pdir);

  Filesystem *fs_;
  const char *base_path_;
  StaticFixedVector<File> files_;
  StaticFixedVector<OpenDir> dirs_;
  uint32_t fds_in_use_{0};  // One bit per fd handed out and not yet closed
  uint32_t append_fds_{0};  // One bit per fd opened with O_APPEND
  uint8_t dirs_in_use_{0};
};

}  // namespace esphome::filesystem

#endif  // USE_FILESYSTEM_VFS
