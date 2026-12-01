#pragma once
#include <algorithm>
#include <cstring>
#include "esphome/components/filesystem/filesystem.h"

namespace esphome::fakefs {
using filesystem::FileInfo;
using filesystem::FsError;
using filesystem::Whence;

// Flat filesystem on a block device with >= 512 byte blocks. Block 0 holds the directory; file i owns a fixed run
// of blocks. Data goes to the media at once, but the directory (file sizes) only on sync() and close(), like FAT.
class FakeFs : public filesystem::Filesystem {
 public:
  using filesystem::Filesystem::Filesystem;
  static constexpr uint8_t NF = 8;
  struct Entry {
    char name[24];
    uint32_t size;
    uint32_t used;
  };
  struct Header {
    char magic[8];
    Entry e[NF];
  };
  // Knobs and counters for the harness
  FsError mount_result{FsError::FS_ERROR_NONE};  // Injected mount failure when not NONE
  void (*on_format)(){nullptr};
  uint32_t mounts{0}, formats{0}, closes{0};
  uint8_t pool_files() const { return this->max_files_; }
  uint8_t pool_dirs() const { return this->max_dirs_; }
  uint16_t mount_count() const { return this->mount_count_; }
  /// Size of name in the directory block on the media itself, or -1
  int32_t raw_size(const char *name) {
    Header h;
    if (this->device_->read(0, 0, &h, sizeof(h)) != storage::StorageError::STORAGE_ERROR_NONE)
      return -2;
    if (memcmp(h.magic, "FAKEFS01", 8) != 0)
      return -3;
    for (auto &e : h.e)
      if (e.used && strcmp(e.name, name + 1) == 0)
        return e.size;
    return -1;
  }

 protected:
  struct Open {
    int8_t entry;
    uint8_t flags;
    uint32_t pos;
  };
  uint32_t blocks_per_file_() const { return (this->device_->get_geometry().block_count - 1) / NF; }
  uint32_t max_size_() const { return this->blocks_per_file_() * this->device_->get_geometry().block_size; }
  int find_(const char *path) const {
    if (path[0] != '/')
      return -2;
    for (int i = 0; i < NF; i++)
      if (this->hdr_.e[i].used && strcmp(this->hdr_.e[i].name, path + 1) == 0)
        return i;
    return -1;
  }
  FsError flush_() {
    if (!this->dirty_)
      return FsError::FS_ERROR_NONE;
    this->dirty_ = false;
    return this->device_->program(0, 0, &this->hdr_, sizeof(this->hdr_)) == storage::StorageError::STORAGE_ERROR_NONE
               ? FsError::FS_ERROR_NONE
               : FsError::FS_ERROR_IO;
  }
  uint32_t data_addr_(int entry, uint32_t pos, uint32_t *block, uint32_t *off) const {
    const uint32_t bs = this->device_->get_geometry().block_size;
    *block = 1 + entry * this->blocks_per_file_() + pos / bs;
    *off = pos % bs;
    return bs - *off;
  }

  FsError fs_init(uint8_t max_files, uint8_t max_dirs) override {
    if (max_files > 32 || max_dirs > 8)
      return FsError::FS_ERROR_INVALID;
    return FsError::FS_ERROR_NONE;
  }
  FsError fs_mount() override {
    this->mounts++;
    if (this->mount_result != FsError::FS_ERROR_NONE)
      return this->mount_result;
    if (this->device_->get_geometry().block_size < 512)
      return FsError::FS_ERROR_INVALID;
    if (this->device_->read(0, 0, &this->hdr_, sizeof(this->hdr_)) != storage::StorageError::STORAGE_ERROR_NONE)
      return FsError::FS_ERROR_IO;
    if (memcmp(this->hdr_.magic, "FAKEFS01", 8) != 0)
      return FsError::FS_ERROR_NO_FILESYSTEM;
    this->dirty_ = false;
    return FsError::FS_ERROR_NONE;
  }
  void fs_unmount() override { this->dirty_ = false; }
  FsError fs_format() override {
    this->formats++;
    if (this->on_format != nullptr)
      this->on_format();
    memset(&this->hdr_, 0, sizeof(this->hdr_));
    memcpy(this->hdr_.magic, "FAKEFS01", 8);
    this->dirty_ = true;
    return this->flush_();
  }
  FsError fs_open(uint8_t slot, const char *path, uint8_t flags) override {
    int i = this->find_(path);
    if (i == -2 || strlen(path) > sizeof(Entry::name))
      return FsError::FS_ERROR_INVALID;
    if (i < 0) {
      if (!(flags & filesystem::OPEN_CREATE))
        return FsError::FS_ERROR_NOT_FOUND;
      for (i = 0; i < NF && this->hdr_.e[i].used; i++) {
      }
      if (i == NF)
        return FsError::FS_ERROR_NO_SPACE;
      memset(&this->hdr_.e[i], 0, sizeof(Entry));
      strcpy(this->hdr_.e[i].name, path + 1);  // NOLINT
      this->hdr_.e[i].used = 1;
      this->dirty_ = true;
    } else if ((flags & filesystem::OPEN_CREATE) && (flags & filesystem::OPEN_EXCLUSIVE)) {
      return FsError::FS_ERROR_EXISTS;
    }
    if (flags & filesystem::OPEN_TRUNCATE) {
      this->hdr_.e[i].size = 0;
      this->dirty_ = true;
    }
    this->open_[slot] = {static_cast<int8_t>(i), flags, (flags & filesystem::OPEN_APPEND) ? this->hdr_.e[i].size : 0};
    return FsError::FS_ERROR_NONE;
  }
  int32_t fs_read(uint8_t slot, void *buf, uint32_t len) override {
    auto &f = this->open_[slot];
    if (!(f.flags & filesystem::OPEN_READ))
      return static_cast<int32_t>(FsError::FS_ERROR_DENIED);
    const uint32_t size = this->hdr_.e[f.entry].size;
    uint32_t n = f.pos >= size ? 0 : std::min(len, size - f.pos);
    uint32_t done = 0;
    while (done < n) {
      uint32_t block, off;
      uint32_t chunk = std::min(this->data_addr_(f.entry, f.pos, &block, &off), n - done);
      if (this->device_->read(block, off, static_cast<uint8_t *>(buf) + done, chunk) !=
          storage::StorageError::STORAGE_ERROR_NONE)
        return static_cast<int32_t>(FsError::FS_ERROR_IO);
      done += chunk;
      f.pos += chunk;
    }
    return static_cast<int32_t>(done);
  }
  int32_t fs_write(uint8_t slot, const void *buf, uint32_t len) override {
    auto &f = this->open_[slot];
    if (!(f.flags & filesystem::OPEN_WRITE))
      return static_cast<int32_t>(FsError::FS_ERROR_DENIED);
    if (f.pos >= this->max_size_())
      return static_cast<int32_t>(FsError::FS_ERROR_NO_SPACE);
    uint32_t n = std::min(len, this->max_size_() - f.pos);
    uint32_t done = 0;
    while (done < n) {
      uint32_t block, off;
      uint32_t chunk = std::min(this->data_addr_(f.entry, f.pos, &block, &off), n - done);
      if (this->device_->program(block, off, static_cast<const uint8_t *>(buf) + done, chunk) !=
          storage::StorageError::STORAGE_ERROR_NONE)
        return static_cast<int32_t>(FsError::FS_ERROR_IO);
      done += chunk;
      f.pos += chunk;
    }
    if (f.pos > this->hdr_.e[f.entry].size) {
      this->hdr_.e[f.entry].size = f.pos;
      this->dirty_ = true;
    }
    return static_cast<int32_t>(done);
  }
  int32_t fs_seek(uint8_t slot, int32_t offset, Whence whence) override {
    auto &f = this->open_[slot];
    int32_t base = 0;
    if (whence == Whence::WHENCE_CURRENT)
      base = static_cast<int32_t>(f.pos);
    if (whence == Whence::WHENCE_END)
      base = static_cast<int32_t>(this->hdr_.e[f.entry].size);
    const int32_t pos = base + offset;
    if (pos < 0 || static_cast<uint32_t>(pos) > this->max_size_())
      return static_cast<int32_t>(FsError::FS_ERROR_INVALID);
    f.pos = pos;
    return pos;
  }
  int32_t fs_tell(uint8_t slot) override { return static_cast<int32_t>(this->open_[slot].pos); }
  int32_t fs_size(uint8_t slot) override { return static_cast<int32_t>(this->hdr_.e[this->open_[slot].entry].size); }
  FsError fs_sync(uint8_t slot) override { return this->flush_(); }
  FsError fs_truncate(uint8_t slot) override {
    auto &f = this->open_[slot];
    if (f.pos < this->hdr_.e[f.entry].size) {
      this->hdr_.e[f.entry].size = f.pos;
      this->dirty_ = true;
    }
    return FsError::FS_ERROR_NONE;
  }
  FsError fs_close(uint8_t slot) override {
    this->closes++;
    return this->flush_();
  }
  FsError fs_open_dir(uint8_t slot, const char *path) override {
    if (strcmp(path, "/") != 0)
      return this->find_(path) >= 0 ? FsError::FS_ERROR_NOT_DIR : FsError::FS_ERROR_NOT_FOUND;
    this->dir_pos_[slot] = 0;
    return FsError::FS_ERROR_NONE;
  }
  FsError fs_read_dir(uint8_t slot, FileInfo &info, char *name, size_t name_size) override {
    while (this->dir_pos_[slot] < NF) {
      const Entry &e = this->hdr_.e[this->dir_pos_[slot]++];
      if (!e.used)
        continue;
      info.size = e.size;
      info.is_dir = false;
      info.mtime = 0;
      strncpy(name, e.name, name_size - 1);
      name[name_size - 1] = 0;
      return FsError::FS_ERROR_NONE;
    }
    return FsError::FS_ERROR_NOT_FOUND;
  }
  FsError fs_close_dir(uint8_t slot) override { return FsError::FS_ERROR_NONE; }
  FsError fs_remove(const char *path) override {
    int i = this->find_(path);
    if (i < 0)
      return FsError::FS_ERROR_NOT_FOUND;
    this->hdr_.e[i].used = 0;
    this->dirty_ = true;
    return this->flush_();
  }
  FsError fs_rename(const char *from, const char *to) override {
    int i = this->find_(from);
    if (i < 0)
      return FsError::FS_ERROR_NOT_FOUND;
    if (to[0] != '/' || strlen(to) > sizeof(Entry::name))
      return FsError::FS_ERROR_INVALID;
    if (this->find_(to) >= 0)
      return FsError::FS_ERROR_EXISTS;
    strcpy(this->hdr_.e[i].name, to + 1);  // NOLINT
    this->dirty_ = true;
    return this->flush_();
  }
  FsError fs_stat(const char *path, FileInfo &info) override {
    if (strcmp(path, "/") == 0) {
      info = {0, 0, true};
      return FsError::FS_ERROR_NONE;
    }
    int i = this->find_(path);
    if (i < 0)
      return FsError::FS_ERROR_NOT_FOUND;
    info = {this->hdr_.e[i].size, 0, false};
    return FsError::FS_ERROR_NONE;
  }
  FsError fs_mkdir(const char *path) override { return FsError::FS_ERROR_INVALID; }
  FsError fs_space(uint64_t &total, uint64_t &free) override {
    total = static_cast<uint64_t>(NF) * this->max_size_();
    uint64_t used = 0;
    for (auto &e : this->hdr_.e)
      if (e.used)
        used += this->max_size_();
    free = total - used;
    return FsError::FS_ERROR_NONE;
  }

  Header hdr_{};
  Open open_[32]{};
  uint8_t dir_pos_[8]{};
  bool dirty_{false};
};

}  // namespace esphome::fakefs
