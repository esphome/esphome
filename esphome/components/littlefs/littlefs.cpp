#if defined(USE_ESP32) || defined(USE_NRF52) || defined(USE_HOST)

#include "littlefs.h"

#include <cinttypes>
#include <cstring>
#include <numeric>

#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome::littlefs {

ESPHOME_LOG_TAG(TAG, "littlefs");

using filesystem::FileInfo;
using filesystem::FsError;
using filesystem::Whence;
using storage::StorageError;

// littlefs keeps two metadata blocks and needs room in a block for its metadata
static constexpr uint32_t MIN_BLOCK_SIZE = 128;
static constexpr uint32_t MIN_BLOCK_COUNT = 2;
static constexpr uint32_t MAX_CACHE_SIZE = 512;
// Erases of a metadata block before littlefs moves it, to spread wear
static constexpr int32_t BLOCK_CYCLES = 500;
// Results are an int32_t byte count
static constexpr uint32_t MAX_TRANSFER = INT32_MAX;
// Storage errors passed through littlefs, below its own error codes, so they reach the caller unchanged
static constexpr int ERR_STORAGE_READ_ONLY = -1000;
static constexpr int ERR_STORAGE_NO_MEDIA = -1001;
// The superblock entry's name, after the block's revision count and the entry's tag
static constexpr char SUPERBLOCK_MAGIC[] = "littlefs";
static constexpr uint32_t SUPERBLOCK_MAGIC_OFFSET = 8;

static FsError to_fs_error(int err) {
  switch (err) {
    case LFS_ERR_OK:
      return FsError::FS_ERROR_NONE;
    case LFS_ERR_NOENT:
    case LFS_ERR_NOATTR:
      return FsError::FS_ERROR_NOT_FOUND;
    case LFS_ERR_EXIST:
      return FsError::FS_ERROR_EXISTS;
    case LFS_ERR_NOTDIR:
      return FsError::FS_ERROR_NOT_DIR;
    case LFS_ERR_ISDIR:
      return FsError::FS_ERROR_IS_DIR;
    case LFS_ERR_NOTEMPTY:
      return FsError::FS_ERROR_DENIED;
    case LFS_ERR_BADF:
      return FsError::FS_ERROR_CLOSED;
    case LFS_ERR_NOSPC:
    case LFS_ERR_FBIG:
      return FsError::FS_ERROR_NO_SPACE;
    case LFS_ERR_INVAL:
    case LFS_ERR_NAMETOOLONG:
      return FsError::FS_ERROR_INVALID;
    case ERR_STORAGE_READ_ONLY:
      return FsError::FS_ERROR_READ_ONLY;
    case ERR_STORAGE_NO_MEDIA:
      return FsError::FS_ERROR_NO_MEDIA;
    default:
      return FsError::FS_ERROR_IO;
  }
}

static int32_t to_result(int32_t res) { return res < 0 ? static_cast<int32_t>(to_fs_error(res)) : res; }

static int to_lfs_error(StorageError err) {
  switch (err) {
    case StorageError::STORAGE_ERROR_NONE:
      return LFS_ERR_OK;
    case StorageError::STORAGE_ERROR_READ_ONLY:
      return ERR_STORAGE_READ_ONLY;
    case StorageError::STORAGE_ERROR_NO_MEDIA:
      return ERR_STORAGE_NO_MEDIA;
    default:
      return LFS_ERR_IO;
  }
}

static void fill_info(const struct lfs_info &entry, FileInfo &info) {
  info.is_dir = entry.type == LFS_TYPE_DIR;
  // littlefs sets the size only for a file
  info.size = info.is_dir ? 0 : entry.size;
  info.mtime = 0;
}

// Block device callbacks

int LittleFs::device_read(const struct lfs_config *c, lfs_block_t block, lfs_off_t off, void *buffer, lfs_size_t size) {
  return to_lfs_error(static_cast<LittleFs *>(c->context)->device_->read(block, off, buffer, size));
}

int LittleFs::device_prog(const struct lfs_config *c, lfs_block_t block, lfs_off_t off, const void *buffer,
                          lfs_size_t size) {
  return to_lfs_error(static_cast<LittleFs *>(c->context)->device_->program(block, off, buffer, size));
}

int LittleFs::device_erase(const struct lfs_config *c, lfs_block_t block) {
  storage::BlockDevice *device = static_cast<LittleFs *>(c->context)->device_;
  // littlefs does not need erased blocks to read as anything in particular, so other media skip the erase
  if (!(device->get_geometry().flags & storage::BLOCK_FLAG_NEEDS_ERASE))
    return LFS_ERR_OK;
  return to_lfs_error(device->erase(block, 1));
}

int LittleFs::device_sync(const struct lfs_config *c) {
  return to_lfs_error(static_cast<LittleFs *>(c->context)->device_->sync());
}

// Filesystem

void LittleFs::dump_config() {
  ESP_LOGCONFIG(TAG, "LittleFS filesystem:");
  Filesystem::dump_config();
  if (this->mounted_) {
    ESP_LOGCONFIG(TAG, "  Cache size: %" PRIu32, static_cast<uint32_t>(this->config_.cache_size));
  }
}

FsError LittleFs::fs_init(uint8_t max_files, uint8_t max_dirs) {
  RAMAllocator<lfs_file_t> file_allocator(RAMAllocator<lfs_file_t>::ALLOC_INTERNAL);
  RAMAllocator<struct lfs_file_config> config_allocator(RAMAllocator<struct lfs_file_config>::ALLOC_INTERNAL);
  RAMAllocator<lfs_dir_t> dir_allocator(RAMAllocator<lfs_dir_t>::ALLOC_INTERNAL);
  if (max_files != 0) {
    this->files_ = file_allocator.allocate(max_files);
    this->file_configs_ = config_allocator.allocate(max_files);
    if (this->files_ == nullptr || this->file_configs_ == nullptr)
      return FsError::FS_ERROR_IO;
    memset(this->files_, 0, max_files * sizeof(lfs_file_t));
    memset(this->file_configs_, 0, max_files * sizeof(struct lfs_file_config));
  }
  if (max_dirs != 0) {
    this->dirs_ = dir_allocator.allocate(max_dirs);
    if (this->dirs_ == nullptr)
      return FsError::FS_ERROR_IO;
    memset(this->dirs_, 0, max_dirs * sizeof(lfs_dir_t));
  }
  this->file_count_ = max_files;
  this->config_.context = this;
  this->config_.read = &LittleFs::device_read;
  this->config_.prog = &LittleFs::device_prog;
  this->config_.erase = &LittleFs::device_erase;
  this->config_.sync = &LittleFs::device_sync;
  this->config_.block_cycles = BLOCK_CYCLES;
  this->config_.lookahead_size = LOOKAHEAD_SIZE;
  this->config_.lookahead_buffer = this->lookahead_;
  return FsError::FS_ERROR_NONE;
}

FsError LittleFs::configure_() {
  const auto &geometry = this->device_->get_geometry();
  const uint32_t read_size = geometry.read_size;
  const uint32_t program_size = geometry.program_size;
  if (geometry.block_size < MIN_BLOCK_SIZE || geometry.block_count < MIN_BLOCK_COUNT ||
      geometry.block_size % read_size != 0 || geometry.block_size % program_size != 0) {
    ESP_LOGE(TAG, "Unsupported device: %" PRIu32 " blocks of %" PRIu32 " bytes", geometry.block_count,
             geometry.block_size);
    return FsError::FS_ERROR_INVALID;
  }
  // The cache is the largest multiple of the read and program sizes that divides the block and fits in
  // MAX_CACHE_SIZE, or one unit when a unit is larger
  const uint32_t unit = std::lcm(read_size, program_size);
  uint32_t cache_size = clamp_at_least(MAX_CACHE_SIZE / unit * unit, unit);
  while (geometry.block_size % cache_size != 0)
    cache_size -= unit;
  const size_t caches_size = static_cast<size_t>(cache_size) * (2 + this->file_count_);
  if (caches_size != this->caches_size_) {
    RAMAllocator<uint8_t> allocator;
    if (this->caches_ != nullptr)
      allocator.deallocate(this->caches_, this->caches_size_);
    this->caches_size_ = 0;
    this->caches_ = allocator.allocate(caches_size);
    if (this->caches_ == nullptr)
      return FsError::FS_ERROR_IO;
    this->caches_size_ = caches_size;
  }
  auto &config = this->config_;
  config.read_size = read_size;
  config.prog_size = program_size;
  config.block_size = geometry.block_size;
  config.block_count = geometry.block_count;
  config.cache_size = cache_size;
  config.read_buffer = this->caches_;
  config.prog_buffer = this->caches_ + cache_size;
  for (uint8_t slot = 0; slot != this->file_count_; slot++)
    this->file_configs_[slot].buffer = this->caches_ + static_cast<size_t>(cache_size) * (2 + slot);
  return FsError::FS_ERROR_NONE;
}

FsError LittleFs::check_writable_() const {
  return (this->device_->get_geometry().flags & storage::BLOCK_FLAG_READ_ONLY) ? FsError::FS_ERROR_READ_ONLY
                                                                               : FsError::FS_ERROR_NONE;
}

bool LittleFs::has_superblock_() {
  // The read cache is free while nothing is mounted
  auto *buf = static_cast<uint8_t *>(this->config_.read_buffer);
  for (uint32_t block = 0; block != MIN_BLOCK_COUNT; block++) {
    if (this->device_->read(block, 0, buf, this->config_.cache_size) == StorageError::STORAGE_ERROR_NONE &&
        memcmp(buf + SUPERBLOCK_MAGIC_OFFSET, SUPERBLOCK_MAGIC, sizeof(SUPERBLOCK_MAGIC) - 1) == 0)
      return true;
  }
  return false;
}

FsError LittleFs::fs_mount() {
  if (FsError err = this->configure_(); err != FsError::FS_ERROR_NONE)
    return err;
  const int err = lfs_mount(&this->lfs_, &this->config_);
  if (err != LFS_ERR_CORRUPT)
    return to_fs_error(err);
  // Blank media can be formatted; a damaged filesystem is left for the user to recover
  if (!this->has_superblock_())
    return FsError::FS_ERROR_NO_FILESYSTEM;
  ESP_LOGE(TAG, "The filesystem is damaged");
  return FsError::FS_ERROR_IO;
}

// lfs_unmount() writes nothing, so handles left open after a media change are dropped with it
void LittleFs::fs_unmount() { lfs_unmount(&this->lfs_); }

FsError LittleFs::fs_format() {
  if (FsError err = this->check_writable_(); err != FsError::FS_ERROR_NONE)
    return err;
  if (FsError err = this->configure_(); err != FsError::FS_ERROR_NONE)
    return err;
  ESP_LOGI(TAG, "Formatting");
  return to_fs_error(lfs_format(&this->lfs_, &this->config_));
}

FsError LittleFs::fs_open(uint8_t slot, const char *path, uint8_t flags) {
  if (flags & (filesystem::OPEN_WRITE | filesystem::OPEN_CREATE | filesystem::OPEN_TRUNCATE)) {
    if (FsError err = this->check_writable_(); err != FsError::FS_ERROR_NONE)
      return err;
  }
  int mode = 0;
  if (flags & filesystem::OPEN_READ)
    mode |= LFS_O_RDONLY;
  if (flags & filesystem::OPEN_WRITE)
    mode |= LFS_O_WRONLY;
  if (flags & filesystem::OPEN_CREATE)
    mode |= LFS_O_CREAT;
  if ((flags & filesystem::OPEN_CREATE) && (flags & filesystem::OPEN_EXCLUSIVE))
    mode |= LFS_O_EXCL;
  if (flags & filesystem::OPEN_TRUNCATE) {
    if (!(flags & filesystem::OPEN_WRITE))
      return FsError::FS_ERROR_DENIED;
    mode |= LFS_O_TRUNC;
  }
  lfs_file_t *file = &this->files_[slot];
  int err = lfs_file_opencfg(&this->lfs_, file, path, mode, &this->file_configs_[slot]);
  if (err < 0)
    return to_fs_error(err);
  // Only the starting position is at the end; unlike LFS_O_APPEND, a seek moves where the next write goes
  if (flags & filesystem::OPEN_APPEND) {
    const lfs_soff_t pos = lfs_file_seek(&this->lfs_, file, 0, LFS_SEEK_END);
    if (pos < 0) {
      lfs_file_close(&this->lfs_, file);
      return to_fs_error(pos);
    }
  }
  return FsError::FS_ERROR_NONE;
}

int32_t LittleFs::fs_read(uint8_t slot, void *buf, uint32_t len) {
  lfs_file_t *file = &this->files_[slot];
  // littlefs asserts on a read from a file not opened for reading
  if ((file->flags & LFS_O_RDONLY) != LFS_O_RDONLY)
    return static_cast<int32_t>(FsError::FS_ERROR_DENIED);
  return to_result(lfs_file_read(&this->lfs_, file, buf, clamp_at_most(len, MAX_TRANSFER)));
}

int32_t LittleFs::fs_write(uint8_t slot, const void *buf, uint32_t len) {
  lfs_file_t *file = &this->files_[slot];
  if ((file->flags & LFS_O_WRONLY) != LFS_O_WRONLY)
    return static_cast<int32_t>(FsError::FS_ERROR_DENIED);
  const lfs_soff_t start = lfs_file_tell(&this->lfs_, file);
  const lfs_ssize_t res = lfs_file_write(&this->lfs_, file, buf, clamp_at_most(len, MAX_TRANSFER));
  // A write that fails part way has stored what came before the failure; report that as a short write, as FAT does
  if (res < 0 && start >= 0) {
    const lfs_soff_t stored = lfs_file_tell(&this->lfs_, file) - start;
    if (stored > 0)
      return static_cast<int32_t>(stored);
  }
  return to_result(res);
}

int32_t LittleFs::fs_seek(uint8_t slot, int32_t offset, Whence whence) {
  int mode = LFS_SEEK_SET;
  if (whence == Whence::WHENCE_CURRENT) {
    mode = LFS_SEEK_CUR;
  } else if (whence == Whence::WHENCE_END) {
    mode = LFS_SEEK_END;
  }
  return to_result(lfs_file_seek(&this->lfs_, &this->files_[slot], offset, mode));
}

int32_t LittleFs::fs_tell(uint8_t slot) { return to_result(lfs_file_tell(&this->lfs_, &this->files_[slot])); }

int32_t LittleFs::fs_size(uint8_t slot) { return to_result(lfs_file_size(&this->lfs_, &this->files_[slot])); }

FsError LittleFs::fs_sync(uint8_t slot) { return to_fs_error(lfs_file_sync(&this->lfs_, &this->files_[slot])); }

FsError LittleFs::fs_truncate(uint8_t slot) {
  lfs_file_t *file = &this->files_[slot];
  if ((file->flags & LFS_O_WRONLY) != LFS_O_WRONLY)
    return FsError::FS_ERROR_DENIED;
  const lfs_soff_t pos = lfs_file_tell(&this->lfs_, file);
  if (pos < 0)
    return to_fs_error(pos);
  return to_fs_error(lfs_file_truncate(&this->lfs_, file, pos));
}

FsError LittleFs::fs_close(uint8_t slot) {
  lfs_file_t *file = &this->files_[slot];
  // After a failed write, littlefs closes without storing anything written since the file was opened. A sync keeps
  // the data written before the failure, as FAT does, or reports why it cannot.
  int err = (file->flags & LFS_F_ERRED) ? lfs_file_sync(&this->lfs_, file) : LFS_ERR_OK;
  const int close_err = lfs_file_close(&this->lfs_, file);
  if (err == LFS_ERR_OK)
    err = close_err;
  return to_fs_error(err);
}

FsError LittleFs::fs_open_dir(uint8_t slot, const char *path) {
  return to_fs_error(lfs_dir_open(&this->lfs_, &this->dirs_[slot], path));
}

FsError LittleFs::fs_read_dir(uint8_t slot, FileInfo &info, char *name, size_t name_size) {
  struct lfs_info entry;
  for (;;) {
    const int res = lfs_dir_read(&this->lfs_, &this->dirs_[slot], &entry);
    if (res < 0)
      return to_fs_error(res);
    if (res == 0)
      return FsError::FS_ERROR_NOT_FOUND;
    if (strcmp(entry.name, ".") != 0 && strcmp(entry.name, "..") != 0)
      break;
  }
  fill_info(entry, info);
  strncpy(name, entry.name, name_size - 1);
  name[name_size - 1] = 0;
  return FsError::FS_ERROR_NONE;
}

FsError LittleFs::fs_close_dir(uint8_t slot) { return to_fs_error(lfs_dir_close(&this->lfs_, &this->dirs_[slot])); }

FsError LittleFs::fs_remove(const char *path) {
  if (FsError err = this->check_writable_(); err != FsError::FS_ERROR_NONE)
    return err;
  return to_fs_error(lfs_remove(&this->lfs_, path));
}

FsError LittleFs::fs_rename(const char *from, const char *to) {
  if (FsError err = this->check_writable_(); err != FsError::FS_ERROR_NONE)
    return err;
  // littlefs replaces an existing target; refuse it, as the FAT filesystem does
  struct lfs_info entry;
  const int err = lfs_stat(&this->lfs_, to, &entry);
  if (err == LFS_ERR_OK)
    return FsError::FS_ERROR_EXISTS;
  if (err != LFS_ERR_NOENT)
    return to_fs_error(err);
  return to_fs_error(lfs_rename(&this->lfs_, from, to));
}

FsError LittleFs::fs_stat(const char *path, FileInfo &info) {
  struct lfs_info entry;
  const int err = lfs_stat(&this->lfs_, path, &entry);
  if (err != LFS_ERR_OK)
    return to_fs_error(err);
  fill_info(entry, info);
  return FsError::FS_ERROR_NONE;
}

FsError LittleFs::fs_mkdir(const char *path) {
  if (FsError err = this->check_writable_(); err != FsError::FS_ERROR_NONE)
    return err;
  return to_fs_error(lfs_mkdir(&this->lfs_, path));
}

FsError LittleFs::fs_space(uint64_t &total, uint64_t &free) {
  // Counting the blocks in use reads all the metadata. littlefs counts a block shared by an open file and its last
  // commit twice, so the free space can read low while a file is open for writing.
  const lfs_ssize_t used = lfs_fs_size(&this->lfs_);
  if (used < 0)
    return to_fs_error(used);
  const uint64_t block_size = this->config_.block_size;
  total = block_size * this->config_.block_count;
  free = block_size * (this->config_.block_count - clamp_at_most<uint32_t>(used, this->config_.block_count));
  return FsError::FS_ERROR_NONE;
}

}  // namespace esphome::littlefs

#endif  // USE_ESP32 || USE_HOST
