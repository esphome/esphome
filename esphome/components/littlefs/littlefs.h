#pragma once

#if defined(USE_ESP32) || defined(USE_NRF52) || defined(USE_HOST)

#include <lfs.h>

#include "esphome/components/filesystem/filesystem.h"

namespace esphome::littlefs {

/// The littlefs filesystem on any block device. It is safe against power loss and spreads wear over the blocks, so
/// it suits flash that must be erased before it is written. File times are not recorded.
class LittleFs final : public filesystem::Filesystem {
 public:
  using filesystem::Filesystem::Filesystem;

  void dump_config() override;

 protected:
  filesystem::FsError fs_init(uint8_t max_files, uint8_t max_dirs) override;
  filesystem::FsError fs_mount() override;
  void fs_unmount() override;
  filesystem::FsError fs_format() override;
  filesystem::FsError fs_open(uint8_t slot, const char *path, uint8_t flags) override;
  int32_t fs_read(uint8_t slot, void *buf, uint32_t len) override;
  int32_t fs_write(uint8_t slot, const void *buf, uint32_t len) override;
  int32_t fs_seek(uint8_t slot, int32_t offset, filesystem::Whence whence) override;
  int32_t fs_tell(uint8_t slot) override;
  int32_t fs_size(uint8_t slot) override;
  filesystem::FsError fs_sync(uint8_t slot) override;
  filesystem::FsError fs_truncate(uint8_t slot) override;
  filesystem::FsError fs_close(uint8_t slot) override;
  filesystem::FsError fs_open_dir(uint8_t slot, const char *path) override;
  filesystem::FsError fs_read_dir(uint8_t slot, filesystem::FileInfo &info, char *name, size_t name_size) override;
  filesystem::FsError fs_close_dir(uint8_t slot) override;
  filesystem::FsError fs_remove(const char *path) override;
  filesystem::FsError fs_rename(const char *from, const char *to) override;
  filesystem::FsError fs_stat(const char *path, filesystem::FileInfo &info) override;
  filesystem::FsError fs_mkdir(const char *path) override;
  filesystem::FsError fs_space(uint64_t &total, uint64_t &free) override;

  /// Fill in config_ from the device geometry, and size the caches for it. FS_ERROR_INVALID when littlefs cannot
  /// use the device.
  filesystem::FsError configure_();
  /// FS_ERROR_READ_ONLY when the device cannot be written
  filesystem::FsError check_writable_() const;
  /// True when block 0 or 1 holds the littlefs superblock, so a mount that failed found a damaged filesystem
  bool has_superblock_();

  // The block device callbacks littlefs makes, with this object as the context
  static int device_read(const struct lfs_config *c, lfs_block_t block, lfs_off_t off, void *buffer, lfs_size_t size);
  static int device_prog(const struct lfs_config *c, lfs_block_t block, lfs_off_t off, const void *buffer,
                         lfs_size_t size);
  static int device_erase(const struct lfs_config *c, lfs_block_t block);
  static int device_sync(const struct lfs_config *c);

  static constexpr lfs_size_t LOOKAHEAD_SIZE = 32;

  lfs_t lfs_{};
  struct lfs_config config_{};
  lfs_file_t *files_{nullptr};
  struct lfs_file_config *file_configs_{nullptr};
  lfs_dir_t *dirs_{nullptr};
  // The read and program caches, then one cache per file; kept across mounts while the cache size stays the same
  uint8_t *caches_{nullptr};
  size_t caches_size_{0};
  alignas(8) uint8_t lookahead_[LOOKAHEAD_SIZE]{};
  uint8_t file_count_{0};
};

}  // namespace esphome::littlefs

#endif  // USE_ESP32 || USE_HOST
