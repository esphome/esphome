#pragma once

#include "esphome/core/defines.h"
#ifdef USE_FILE

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

#include "esphome/components/filesystem/filesystem.h"
#include "esphome/core/helpers.h"
#include "esphome/core/time.h"

namespace esphome::file {

/** A path on a filesystem, which may or may not name an existing file or directory.
 *
 * Nothing is cached: each query asks the filesystem, so it sees changes made elsewhere and a change of media.
 * A query that fails, including for a path that was never set, reports no file; the filesystem's
 * last_error() says why.
 */
class FileRef {
 public:
  FileRef(filesystem::Filesystem *fs, size_t max_path_length, const char *path);

  /// Change the path. Returns false, keeping the old path, unless it is absolute and at most max_path_length long.
  bool set_path(const char *path);
  bool set_path(const std::string &path) { return this->set_path(path.c_str()); }
  const char *get_path() const { return this->path_.get(); }
  filesystem::Filesystem *get_filesystem() const { return this->fs_; }
  /// Called before a path change, write, rename, copy or remove, so a holder of an open handle can close it first.
  void set_on_change(InstanceCallback<void()> callback) { this->on_change_ = callback; }

  /// Fetch size, modification time and type in one call.
  filesystem::FsError stat(filesystem::FileInfo &info) const;
  bool exists() const;
  bool is_file() const;
  bool is_directory() const;
  /// The size in bytes, or 0 when there is no file.
  uint32_t get_size() const;
  /// The last modification time in local time; not is_valid() when there is no file or it is not recorded.
  ESPTime get_modified() const;

  filesystem::File open(uint8_t flags) const { return this->fs_->open(this->target_(), flags); }
  filesystem::FsError remove() const {
    this->release_();
    return this->fs_->remove(this->target_());
  }

  /// Write to the file, creating it; add to the end, or replace what it holds. A failure is logged.
  filesystem::FsError write(const void *data, size_t len, bool append) const;
  /// Write printf-formatted text, at most FORMAT_BUFFER_SIZE - 1 bytes; longer text is cut and a warning logged.
  filesystem::FsError write_printf(bool append, const char *format, ...) const __attribute__((format(printf, 3, 4)));

  /// Rename or move the file on its filesystem; with update_path, the path then names the new place.
  filesystem::FsError rename(const char *to, bool update_path);
  filesystem::FsError rename(const std::string &to, bool update_path) { return this->rename(to.c_str(), update_path); }
  /// Copy the file to another path on its filesystem, replacing a file there.
  filesystem::FsError copy_to(const char *to) const;
  filesystem::FsError copy_to(const std::string &to) const { return this->copy_to(to.c_str()); }
  /// Create the directory the path names, and any missing directories above it; with parent_only, only those above.
  filesystem::FsError make_directories(bool parent_only) const;

  static constexpr size_t FORMAT_BUFFER_SIZE = 256;
  static constexpr size_t COPY_BUFFER_SIZE = 512;

 protected:
  // An unset path is empty, which a driver may take as the root directory; the filesystem refuses nullptr
  const char *target_() const { return this->path_[0] == 0 ? nullptr : this->path_.get(); }
  bool valid_path_(const char *path) const;
  // A filesystem may refuse to change or open again a file that is open
  void release_() const {
    if (this->on_change_.is_set())
      this->on_change_.invoke();
  }
  filesystem::FsError report_(const LogString *what, filesystem::FsError error) const;

  filesystem::Filesystem *fs_;
  InstanceCallback<void()> on_change_{};
  std::unique_ptr<char[]> path_;
  size_t max_path_length_;
};

}  // namespace esphome::file

#endif  // USE_FILE
