#if defined(USE_ESP32) || defined(USE_HOST)

#include <gtest/gtest.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "esphome/components/littlefs/littlefs.h"
#include "esphome/components/storage/block_device.h"

namespace esphome::littlefs::testing {

using filesystem::Dir;
using filesystem::File;
using filesystem::FileInfo;
using filesystem::FsError;
using filesystem::Whence;
using storage::StorageError;
using namespace filesystem;  // NOLINT(google-build-using-namespace)

// A disk in RAM that behaves like NOR flash: programming only clears bits, and erase sets a block to 0xFF.
class FlashDisk : public storage::BlockDevice {
 public:
  FlashDisk(uint32_t block_size, uint32_t block_count, uint8_t flags = storage::BLOCK_FLAG_NEEDS_ERASE)
      : data_(static_cast<size_t>(block_size) * block_count, 0xFF) {
    this->geometry_.block_size = block_size;
    this->geometry_.block_count = block_count;
    this->geometry_.flags = flags;
  }
  void set_program_size(uint16_t size) { this->geometry_.program_size = size; }
  void set_read_only() { this->geometry_.flags |= storage::BLOCK_FLAG_READ_ONLY; }
  uint8_t *raw(uint32_t block) { return this->data_.data() + this->offset_(block, 0); }

  int erases{0};
  int syncs{0};

 protected:
  StorageError device_read(uint32_t block, uint32_t offset, void *buf, uint32_t len) override {
    memcpy(buf, this->data_.data() + this->offset_(block, offset), len);
    return StorageError::STORAGE_ERROR_NONE;
  }
  StorageError device_program(uint32_t block, uint32_t offset, const void *buf, uint32_t len) override {
    const auto *src = static_cast<const uint8_t *>(buf);
    uint8_t *dst = this->data_.data() + this->offset_(block, offset);
    for (uint32_t i = 0; i != len; i++)
      dst[i] &= src[i];
    return StorageError::STORAGE_ERROR_NONE;
  }
  StorageError device_erase(uint32_t block, uint32_t count) override {
    memset(this->data_.data() + this->offset_(block, 0), 0xFF, static_cast<size_t>(count) * this->geometry_.block_size);
    this->erases += count;
    return StorageError::STORAGE_ERROR_NONE;
  }
  StorageError device_sync() override {
    this->syncs++;
    return StorageError::STORAGE_ERROR_NONE;
  }
  size_t offset_(uint32_t block, uint32_t offset) const {
    return static_cast<size_t>(block) * this->geometry_.block_size + offset;
  }

  std::vector<uint8_t> data_;
};

class LittleFsTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->fs_.set_pool_sizes(2, 1);
    this->fs_.set_format_if_mount_failed(true);
    this->fs_.call();
  }

  static void write_file(Filesystem &fs, const char *path, const std::string &text) {
    File f = fs.open(path, OPEN_WRITE | OPEN_CREATE | OPEN_TRUNCATE);
    ASSERT_TRUE(f);
    EXPECT_EQ(f.write(text.data(), text.size()), static_cast<int32_t>(text.size()));
    EXPECT_EQ(f.close(), FsError::FS_ERROR_NONE);
  }

  static std::string read_file(Filesystem &fs, const char *path) {
    File f = fs.open(path, OPEN_READ);
    if (!f)
      return "<" + std::string(LOG_STR_ARG(fs_error_to_string(fs.last_error()))) + ">";
    std::string text(static_cast<size_t>(f.size()), 0);
    EXPECT_EQ(f.read(text.data(), text.size()), static_cast<int32_t>(text.size()));
    return text;
  }

  FlashDisk disk_{4096, 16};
  LittleFs fs_{&disk_};
};

TEST_F(LittleFsTest, FormatsBlankFlashAndMounts) {
  EXPECT_TRUE(this->fs_.is_mounted());
  EXPECT_GT(this->disk_.erases, 0);
  FileInfo info;
  ASSERT_EQ(this->fs_.stat("/", info), FsError::FS_ERROR_NONE);
  EXPECT_TRUE(info.is_dir);
}

TEST(LittleFs, BlankFlashIsNoFilesystemWithoutFormat) {
  FlashDisk disk{4096, 16};
  LittleFs fs{&disk};
  fs.call();
  EXPECT_FALSE(fs.is_mounted());
  EXPECT_EQ(fs.mount(), FsError::FS_ERROR_NO_FILESYSTEM);
  EXPECT_EQ(fs.format(), FsError::FS_ERROR_NONE);
  EXPECT_TRUE(fs.is_mounted());
}

TEST_F(LittleFsTest, FilesSurviveAnotherMount) {
  write_file(this->fs_, "/hello.txt", "hello littlefs");
  EXPECT_EQ(this->fs_.unmount(), FsError::FS_ERROR_NONE);
  LittleFs again{&this->disk_};
  again.call();
  ASSERT_TRUE(again.is_mounted());
  EXPECT_EQ(read_file(again, "/hello.txt"), "hello littlefs");
}

TEST_F(LittleFsTest, LargeFileSpansBlocks) {
  std::string text;
  for (int i = 0; text.size() < 20000; i++) {
    char number[12];
    snprintf(number, sizeof(number), "%d,", i);
    text += number;
  }
  write_file(this->fs_, "/big.txt", text);
  EXPECT_EQ(read_file(this->fs_, "/big.txt"), text);
  File f = this->fs_.open("/big.txt", OPEN_READ);
  ASSERT_TRUE(f);
  EXPECT_EQ(f.seek(10000), 10000);
  char part[8];
  EXPECT_EQ(f.read(part, sizeof(part)), 8);
  EXPECT_EQ(std::string(part, sizeof(part)), text.substr(10000, sizeof(part)));
  EXPECT_EQ(f.seek(-8, Whence::WHENCE_END), static_cast<int32_t>(text.size() - 8));
  EXPECT_EQ(f.seek(-4, Whence::WHENCE_CURRENT), static_cast<int32_t>(text.size() - 12));
  EXPECT_EQ(f.tell(), static_cast<int32_t>(text.size() - 12));
}

TEST_F(LittleFsTest, AppendStartsAtTheEndButCanSeek) {
  write_file(this->fs_, "/log.txt", "one");
  {
    File f = this->fs_.open("/log.txt", OPEN_WRITE | OPEN_APPEND);
    ASSERT_TRUE(f);
    EXPECT_EQ(f.tell(), 3);
    EXPECT_EQ(f.write(",two", 4), 4);
    EXPECT_EQ(f.seek(0), 0);
    EXPECT_EQ(f.write("O", 1), 1);
  }
  EXPECT_EQ(read_file(this->fs_, "/log.txt"), "One,two");
}

TEST_F(LittleFsTest, OpenModesAreEnforced) {
  write_file(this->fs_, "/a.txt", "abc");
  {
    File f = this->fs_.open("/a.txt", OPEN_READ);
    ASSERT_TRUE(f);
    EXPECT_EQ(f.write("x", 1), static_cast<int32_t>(FsError::FS_ERROR_DENIED));
    EXPECT_EQ(f.truncate(), FsError::FS_ERROR_DENIED);
  }
  {
    File f = this->fs_.open("/a.txt", OPEN_WRITE);
    ASSERT_TRUE(f);
    char c;
    EXPECT_EQ(f.read(&c, 1), static_cast<int32_t>(FsError::FS_ERROR_DENIED));
  }
  EXPECT_FALSE(this->fs_.open("/a.txt", OPEN_READ | OPEN_TRUNCATE));
  EXPECT_EQ(this->fs_.last_error(), FsError::FS_ERROR_DENIED);
  EXPECT_FALSE(this->fs_.open("/a.txt", OPEN_WRITE | OPEN_CREATE | OPEN_EXCLUSIVE));
  EXPECT_EQ(this->fs_.last_error(), FsError::FS_ERROR_EXISTS);
  EXPECT_FALSE(this->fs_.open("/missing.txt", OPEN_READ));
  EXPECT_EQ(this->fs_.last_error(), FsError::FS_ERROR_NOT_FOUND);
  EXPECT_EQ(read_file(this->fs_, "/a.txt"), "abc");
}

TEST_F(LittleFsTest, TruncateCutsAtThePosition) {
  write_file(this->fs_, "/t.txt", "0123456789");
  {
    File f = this->fs_.open("/t.txt", OPEN_READ | OPEN_WRITE);
    ASSERT_TRUE(f);
    EXPECT_EQ(f.seek(4), 4);
    EXPECT_EQ(f.truncate(), FsError::FS_ERROR_NONE);
    EXPECT_EQ(f.size(), 4);
  }
  EXPECT_EQ(read_file(this->fs_, "/t.txt"), "0123");
}

TEST_F(LittleFsTest, DirectoriesListWithoutDotEntries) {
  ASSERT_EQ(this->fs_.mkdir("/d"), FsError::FS_ERROR_NONE);
  EXPECT_EQ(this->fs_.mkdir("/d"), FsError::FS_ERROR_EXISTS);
  ASSERT_EQ(this->fs_.mkdir("/d/sub"), FsError::FS_ERROR_NONE);
  write_file(this->fs_, "/d/f.txt", "12345");
  Dir dir = this->fs_.open_dir("/d");
  ASSERT_TRUE(dir);
  std::vector<std::string> names;
  FileInfo info;
  char name[64];
  while (dir.read_next(info, name, sizeof(name)) == FsError::FS_ERROR_NONE) {
    names.emplace_back(name);
    if (names.back() == "f.txt") {
      EXPECT_FALSE(info.is_dir);
      EXPECT_EQ(info.size, 5U);
    } else {
      EXPECT_TRUE(info.is_dir);
    }
  }
  EXPECT_EQ(names, (std::vector<std::string>{"f.txt", "sub"}));
  EXPECT_EQ(dir.close(), FsError::FS_ERROR_NONE);
  EXPECT_FALSE(this->fs_.open_dir("/d/f.txt"));
  EXPECT_EQ(this->fs_.last_error(), FsError::FS_ERROR_NOT_DIR);
}

TEST_F(LittleFsTest, RemoveAndRename) {
  ASSERT_EQ(this->fs_.mkdir("/d"), FsError::FS_ERROR_NONE);
  write_file(this->fs_, "/d/a.txt", "a");
  write_file(this->fs_, "/b.txt", "b");
  EXPECT_EQ(this->fs_.remove("/d"), FsError::FS_ERROR_DENIED);
  EXPECT_EQ(this->fs_.rename("/b.txt", "/d/a.txt"), FsError::FS_ERROR_EXISTS);
  EXPECT_EQ(read_file(this->fs_, "/d/a.txt"), "a");
  EXPECT_EQ(this->fs_.rename("/b.txt", "/d/b.txt"), FsError::FS_ERROR_NONE);
  EXPECT_EQ(read_file(this->fs_, "/d/b.txt"), "b");
  EXPECT_EQ(this->fs_.remove("/d/a.txt"), FsError::FS_ERROR_NONE);
  EXPECT_EQ(this->fs_.remove("/d/b.txt"), FsError::FS_ERROR_NONE);
  EXPECT_EQ(this->fs_.remove("/d"), FsError::FS_ERROR_NONE);
  FileInfo info;
  EXPECT_EQ(this->fs_.stat("/d", info), FsError::FS_ERROR_NOT_FOUND);
}

TEST_F(LittleFsTest, SpaceShrinksAsFilesGrowAndFullIsNoSpace) {
  uint64_t total = 0;
  uint64_t free_before = 0;
  ASSERT_EQ(this->fs_.space(total, free_before), FsError::FS_ERROR_NONE);
  EXPECT_EQ(total, 16U * 4096U);
  File f = this->fs_.open("/fill.bin", OPEN_WRITE | OPEN_CREATE);
  ASSERT_TRUE(f);
  std::vector<uint8_t> chunk(1024, 0x5A);
  int32_t res = 0;
  for (int i = 0; i != 100; i++) {
    res = f.write(chunk.data(), chunk.size());
    if (res < 0)
      break;
  }
  EXPECT_EQ(res, static_cast<int32_t>(FsError::FS_ERROR_NO_SPACE));
  f.close();
  EXPECT_EQ(this->fs_.remove("/fill.bin"), FsError::FS_ERROR_NONE);
  write_file(this->fs_, "/small.bin", std::string(8000, 'x'));
  uint64_t free_after = 0;
  ASSERT_EQ(this->fs_.space(total, free_after), FsError::FS_ERROR_NONE);
  EXPECT_LT(free_after, free_before);
}

TEST_F(LittleFsTest, CloseAfterNoSpaceKeepsDataOrFails) {
  File f = this->fs_.open("/fill.bin", OPEN_WRITE | OPEN_CREATE);
  ASSERT_TRUE(f);
  std::vector<uint8_t> chunk(1024, 0x5A);
  uint32_t written = 0;
  int32_t res = 0;
  for (int i = 0; i != 100; i++) {
    res = f.write(chunk.data(), chunk.size());
    if (res < 0)
      break;
    written += res;
  }
  ASSERT_EQ(res, static_cast<int32_t>(FsError::FS_ERROR_NO_SPACE));
  ASSERT_GT(written, 0U);
  EXPECT_NE(written % chunk.size(), 0U);  // the last write that stored anything was short
  const FsError closed = f.close();
  FileInfo info;
  ASSERT_EQ(this->fs_.stat("/fill.bin", info), FsError::FS_ERROR_NONE);
  // A close that reports success must not lose what was written before the failure
  if (closed == FsError::FS_ERROR_NONE) {
    EXPECT_EQ(info.size, written);
  } else {
    EXPECT_LT(info.size, written);
  }
}

TEST(LittleFs, MediaWithoutEraseIsNeverErased) {
  FlashDisk disk{512, 64, 0};
  LittleFs fs{&disk};
  fs.set_format_if_mount_failed(true);
  fs.call();
  ASSERT_TRUE(fs.is_mounted());
  File f = fs.open("/x", OPEN_WRITE | OPEN_CREATE);
  ASSERT_TRUE(f);
  EXPECT_EQ(f.write("x", 1), 1);
  EXPECT_EQ(f.close(), FsError::FS_ERROR_NONE);
  EXPECT_EQ(disk.erases, 0);
}

TEST(LittleFs, WritesInProgramUnits) {
  FlashDisk disk{4096, 8};
  disk.set_program_size(16);
  LittleFs fs{&disk};
  fs.set_format_if_mount_failed(true);
  fs.call();
  ASSERT_TRUE(fs.is_mounted());
  File f = fs.open("/x", OPEN_WRITE | OPEN_CREATE);
  ASSERT_TRUE(f);
  EXPECT_EQ(f.write("abc", 3), 3);
  EXPECT_EQ(f.close(), FsError::FS_ERROR_NONE);
  File r = fs.open("/x", OPEN_READ);
  char text[4]{};
  EXPECT_EQ(r.read(text, 3), 3);
  EXPECT_STREQ(text, "abc");
}

TEST(LittleFs, DamagedFilesystemIsNotFormatted) {
  FlashDisk disk{4096, 16};
  {
    LittleFs fs{&disk};
    fs.set_format_if_mount_failed(true);
    fs.call();
    ASSERT_TRUE(fs.is_mounted());
    ASSERT_EQ(fs.unmount(), FsError::FS_ERROR_NONE);
  }
  // Keep the superblock name, break the rest of both superblock blocks
  for (uint32_t block = 0; block != 2; block++)
    memset(disk.raw(block) + 16, 0, 4096 - 16);
  const int erases = disk.erases;
  LittleFs fs{&disk};
  fs.set_format_if_mount_failed(true);
  fs.call();
  EXPECT_FALSE(fs.is_mounted());
  EXPECT_EQ(fs.mount(), FsError::FS_ERROR_IO);
  EXPECT_EQ(disk.erases, erases);
  EXPECT_EQ(memcmp(disk.raw(0) + 8, "littlefs", 8) == 0 || memcmp(disk.raw(1) + 8, "littlefs", 8) == 0, true);
}

TEST_F(LittleFsTest, DirectoryHasNoSize) {
  write_file(this->fs_, "/f.txt", "12345");
  ASSERT_EQ(this->fs_.mkdir("/d"), FsError::FS_ERROR_NONE);
  FileInfo info;
  info.size = 99;
  ASSERT_EQ(this->fs_.stat("/d", info), FsError::FS_ERROR_NONE);
  EXPECT_TRUE(info.is_dir);
  EXPECT_EQ(info.size, 0U);
}

TEST(LittleFs, ReadOnlyMediaRefusesChanges) {
  FlashDisk disk{4096, 16};
  {
    LittleFs fs{&disk};
    fs.set_format_if_mount_failed(true);
    fs.call();
    ASSERT_TRUE(fs.is_mounted());
    File f = fs.open("/a.txt", OPEN_WRITE | OPEN_CREATE);
    ASSERT_TRUE(f);
    EXPECT_EQ(f.write("abc", 3), 3);
    EXPECT_EQ(f.close(), FsError::FS_ERROR_NONE);
    ASSERT_EQ(fs.mkdir("/d"), FsError::FS_ERROR_NONE);
    ASSERT_EQ(fs.unmount(), FsError::FS_ERROR_NONE);
  }
  disk.set_read_only();
  LittleFs fs{&disk};
  fs.set_pool_sizes(2, 1);
  fs.call();
  ASSERT_TRUE(fs.is_mounted());
  File r = fs.open("/a.txt", OPEN_READ);
  char text[4]{};
  ASSERT_TRUE(r);
  EXPECT_EQ(r.read(text, 3), 3);
  EXPECT_STREQ(text, "abc");
  EXPECT_FALSE(fs.open("/a.txt", OPEN_WRITE));
  EXPECT_EQ(fs.last_error(), FsError::FS_ERROR_READ_ONLY);
  EXPECT_FALSE(fs.open("/b.txt", OPEN_READ | OPEN_CREATE));
  EXPECT_EQ(fs.last_error(), FsError::FS_ERROR_READ_ONLY);
  EXPECT_EQ(fs.mkdir("/e"), FsError::FS_ERROR_READ_ONLY);
  EXPECT_EQ(fs.remove("/a.txt"), FsError::FS_ERROR_READ_ONLY);
  EXPECT_EQ(fs.rename("/a.txt", "/c.txt"), FsError::FS_ERROR_READ_ONLY);
  EXPECT_EQ(fs.format(), FsError::FS_ERROR_READ_ONLY);
}

TEST(LittleFs, LargeProgramUnit) {
  FlashDisk disk{4096, 16};
  disk.set_program_size(1024);
  LittleFs fs{&disk};
  fs.set_format_if_mount_failed(true);
  fs.call();
  ASSERT_TRUE(fs.is_mounted());
  File f = fs.open("/x", OPEN_WRITE | OPEN_CREATE);
  ASSERT_TRUE(f);
  EXPECT_EQ(f.write("abc", 3), 3);
  EXPECT_EQ(f.close(), FsError::FS_ERROR_NONE);
  File r = fs.open("/x", OPEN_READ);
  char text[4]{};
  ASSERT_TRUE(r);
  EXPECT_EQ(r.read(text, 3), 3);
  EXPECT_STREQ(text, "abc");
}

TEST(LittleFs, NoOpenHandles) {
  FlashDisk disk{4096, 16};
  LittleFs fs{&disk};
  fs.set_pool_sizes(0, 0);
  fs.set_format_if_mount_failed(true);
  fs.call();
  EXPECT_TRUE(fs.is_mounted());
  EXPECT_EQ(fs.mkdir("/d"), FsError::FS_ERROR_NONE);
}

TEST(LittleFs, TooSmallBlocksAreRefused) {
  FlashDisk disk{64, 64};
  LittleFs fs{&disk};
  fs.set_format_if_mount_failed(true);
  fs.call();
  EXPECT_FALSE(fs.is_mounted());
  EXPECT_EQ(fs.mount(), FsError::FS_ERROR_INVALID);
}

}  // namespace esphome::littlefs::testing

#endif  // USE_ESP32 || USE_HOST
