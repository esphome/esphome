#pragma once

#include <algorithm>
#include <array>
#include <cstring>
#include <map>
#include <string>

#include "esphome/components/filesystem/filesystem.h"
#include "esphome/components/storage/block_device.h"

namespace esphome::file::testing {

using filesystem::FileInfo;
using filesystem::FsError;
using filesystem::Whence;

class FakeDisk : public storage::BlockDevice {
 public:
  FakeDisk() {
    this->geometry_.block_size = 512;
    this->geometry_.block_count = 16;
  }

 protected:
  storage::StorageError device_read(uint32_t, uint32_t, void *, uint32_t) override {
    return storage::StorageError::STORAGE_ERROR_NONE;
  }
  storage::StorageError device_program(uint32_t, uint32_t, const void *, uint32_t) override {
    return storage::StorageError::STORAGE_ERROR_NONE;
  }
};

// Directory entries for the queries FileRef makes, and file contents for writes.
// Open files are locked as FatFs locks them: no rename or remove, and one writer or several readers.
class FakeFs : public filesystem::Filesystem {
 public:
  using Filesystem::Filesystem;

  std::map<std::string, FileInfo> entries;
  std::map<std::string, std::string> contents;
  std::string last_stat;
  std::string last_open;
  std::string last_remove;
  bool fail_open{false};
  bool fail_write{false};
  bool fail_sync{false};
  int syncs{0};

 protected:
  FsError fs_init(uint8_t, uint8_t) override { return FsError::FS_ERROR_NONE; }
  FsError fs_mount() override { return FsError::FS_ERROR_NONE; }
  void fs_unmount() override {}
  FsError fs_format() override { return FsError::FS_ERROR_NONE; }
  FsError fs_open(uint8_t slot, const char *path, uint8_t flags) override {
    this->last_open = path;
    if (this->fail_open)
      return FsError::FS_ERROR_NO_MEDIA;
    const bool known = this->entries.count(path) != 0 || this->contents.count(path) != 0;
    if (!known && ((flags & filesystem::OPEN_CREATE) == 0 || !this->parent_exists_(path)))
      return FsError::FS_ERROR_NOT_FOUND;
    if (this->locked_(path, (flags & filesystem::OPEN_WRITE) != 0))
      return FsError::FS_ERROR_DENIED;
    this->open_paths_[slot] = path;
    this->writing_[slot] = (flags & filesystem::OPEN_WRITE) != 0;
    this->read_pos_[slot] = 0;
    if ((flags & filesystem::OPEN_TRUNCATE) != 0)
      this->contents[path].clear();
    else if ((flags & filesystem::OPEN_CREATE) != 0)
      this->contents[path];
    return FsError::FS_ERROR_NONE;
  }
  int32_t fs_read(uint8_t slot, void *buf, uint32_t len) override {
    const std::string &data = this->contents[this->open_paths_[slot]];
    const size_t count = std::min<size_t>(len, data.size() - std::min(data.size(), this->read_pos_[slot]));
    memcpy(buf, data.data() + this->read_pos_[slot], count);
    this->read_pos_[slot] += count;
    return static_cast<int32_t>(count);
  }
  // Writes always go to the end, which is where FileRef and FileLog write
  int32_t fs_write(uint8_t slot, const void *buf, uint32_t len) override {
    if (this->fail_write)
      return static_cast<int32_t>(FsError::FS_ERROR_IO);
    this->contents[this->open_paths_[slot]].append(static_cast<const char *>(buf), len);
    return static_cast<int32_t>(len);
  }
  int32_t fs_seek(uint8_t, int32_t, Whence) override { return 0; }
  int32_t fs_tell(uint8_t) override { return 0; }
  int32_t fs_size(uint8_t slot) override {
    auto it = this->contents.find(this->open_paths_[slot]);
    return it == this->contents.end() ? 0 : static_cast<int32_t>(it->second.size());
  }
  FsError fs_sync(uint8_t) override {
    this->syncs++;
    return this->fail_sync ? FsError::FS_ERROR_IO : FsError::FS_ERROR_NONE;
  }
  FsError fs_truncate(uint8_t) override { return FsError::FS_ERROR_NONE; }
  FsError fs_close(uint8_t slot) override {
    this->open_paths_[slot].clear();
    return FsError::FS_ERROR_NONE;
  }
  FsError fs_open_dir(uint8_t, const char *) override { return FsError::FS_ERROR_INVALID; }
  FsError fs_read_dir(uint8_t, FileInfo &, char *, size_t) override { return FsError::FS_ERROR_NOT_FOUND; }
  FsError fs_close_dir(uint8_t) override { return FsError::FS_ERROR_NONE; }
  FsError fs_remove(const char *path) override {
    this->last_remove = path;
    if (this->locked_(path, true))
      return FsError::FS_ERROR_DENIED;
    const bool found = (this->entries.erase(path) + this->contents.erase(path)) != 0;
    return found ? FsError::FS_ERROR_NONE : FsError::FS_ERROR_NOT_FOUND;
  }
  FsError fs_rename(const char *from, const char *to) override {
    if (this->locked_(from, true) || this->locked_(to, true))
      return FsError::FS_ERROR_DENIED;
    auto it = this->contents.find(from);
    if (it == this->contents.end())
      return FsError::FS_ERROR_NOT_FOUND;
    this->contents[to] = std::move(it->second);
    this->contents.erase(from);
    return FsError::FS_ERROR_NONE;
  }
  FsError fs_stat(const char *path, FileInfo &info) override {
    this->last_stat = path;
    auto it = this->entries.find(path);
    if (it != this->entries.end()) {
      info = it->second;
      return FsError::FS_ERROR_NONE;
    }
    auto file = this->contents.find(path);
    if (file == this->contents.end())
      return FsError::FS_ERROR_NOT_FOUND;
    info = {.size = static_cast<uint32_t>(file->second.size()), .mtime = 0, .is_dir = false};
    return FsError::FS_ERROR_NONE;
  }
  FsError fs_mkdir(const char *path) override {
    if (this->entries.count(path) != 0 || this->contents.count(path) != 0)
      return FsError::FS_ERROR_EXISTS;
    if (!this->parent_exists_(path))
      return FsError::FS_ERROR_NOT_FOUND;
    this->entries[path] = {.size = 0, .mtime = 0, .is_dir = true};
    return FsError::FS_ERROR_NONE;
  }
  FsError fs_space(uint64_t &total, uint64_t &free) override {
    total = free = 0;
    return FsError::FS_ERROR_NONE;
  }

  bool parent_exists_(const std::string &path) const {
    const size_t slash = path.rfind('/');
    if (slash == 0 || slash == std::string::npos)
      return true;
    auto it = this->entries.find(path.substr(0, slash));
    return it != this->entries.end() && it->second.is_dir;
  }

  // Open for writing, or with write set, open at all
  bool locked_(const std::string &path, bool write) const {
    for (size_t i = 0; i < this->open_paths_.size(); i++) {
      if (this->open_paths_[i] == path && (write || this->writing_[i]))
        return true;
    }
    return false;
  }

  std::array<std::string, 4> open_paths_;
  std::array<bool, 4> writing_{};
  std::array<size_t, 4> read_pos_{};
};

}  // namespace esphome::file::testing
