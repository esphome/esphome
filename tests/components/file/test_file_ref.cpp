#include <gtest/gtest.h>

#include <string>

#include "esphome/components/file/file_ref.h"
#include "fake_fs.h"

namespace esphome::file::testing {

class FileRefTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->fs_.set_pool_sizes(4, 0);
    this->fs_.call();
    this->fs_.entries["/data.bin"] = {.size = 1234, .mtime = 1760000000, .is_dir = false};
    this->fs_.entries["/logs"] = {.size = 0, .mtime = 1750000000, .is_dir = true};
  }

  FakeDisk disk_;
  FakeFs fs_{&disk_};
};

TEST_F(FileRefTest, ReportsAFile) {
  FileRef ref(&this->fs_, 32, "/data.bin");
  EXPECT_STREQ(ref.get_path(), "/data.bin");
  EXPECT_TRUE(ref.exists());
  EXPECT_TRUE(ref.is_file());
  EXPECT_FALSE(ref.is_directory());
  EXPECT_EQ(ref.get_size(), 1234u);
  const ESPTime modified = ref.get_modified();
  ASSERT_TRUE(modified.is_valid());
  EXPECT_EQ(modified.timestamp, 1760000000);
  // No time zone in the test build, so local time is UTC: 2025-10-09 08:53:20
  EXPECT_EQ(modified.year, 2025);
  EXPECT_EQ(modified.month, 10);
  EXPECT_EQ(modified.day_of_month, 9);
  EXPECT_EQ(modified.hour, 8);
  EXPECT_EQ(modified.minute, 53);
  EXPECT_EQ(modified.second, 20);
}

TEST_F(FileRefTest, ReportsADirectory) {
  FileRef ref(&this->fs_, 32, "/logs");
  EXPECT_TRUE(ref.exists());
  EXPECT_FALSE(ref.is_file());
  EXPECT_TRUE(ref.is_directory());
  EXPECT_EQ(ref.get_modified().timestamp, 1750000000);
}

TEST_F(FileRefTest, MissingFileReportsNothing) {
  FileRef ref(&this->fs_, 32, "/missing");
  EXPECT_FALSE(ref.exists());
  EXPECT_FALSE(ref.is_file());
  EXPECT_FALSE(ref.is_directory());
  EXPECT_EQ(ref.get_size(), 0u);
  EXPECT_FALSE(ref.get_modified().is_valid());
  EXPECT_EQ(this->fs_.last_error(), FsError::FS_ERROR_NOT_FOUND);
}

TEST_F(FileRefTest, SeesChangesMadeElsewhere) {
  FileRef ref(&this->fs_, 32, "/new.txt");
  EXPECT_FALSE(ref.exists());
  this->fs_.entries["/new.txt"] = {.size = 5, .mtime = 0, .is_dir = false};
  EXPECT_TRUE(ref.exists());
  EXPECT_EQ(ref.get_size(), 5u);
  // A filesystem that records no time reports 0
  EXPECT_FALSE(ref.get_modified().is_valid());
}

TEST_F(FileRefTest, SetPathChangesTarget) {
  FileRef ref(&this->fs_, 32, "/missing");
  EXPECT_TRUE(ref.set_path(std::string("/data.bin")));
  EXPECT_STREQ(ref.get_path(), "/data.bin");
  EXPECT_EQ(ref.get_size(), 1234u);
}

TEST_F(FileRefTest, SetPathRejectsBadPaths) {
  FileRef ref(&this->fs_, 9, "/data.bin");
  EXPECT_FALSE(ref.set_path("relative"));
  EXPECT_FALSE(ref.set_path(""));
  EXPECT_FALSE(ref.set_path(nullptr));
  EXPECT_FALSE(ref.set_path("/ten-chars"));
  EXPECT_STREQ(ref.get_path(), "/data.bin");
  EXPECT_TRUE(ref.set_path("/nine-chr"));
  EXPECT_STREQ(ref.get_path(), "/nine-chr");
}

TEST_F(FileRefTest, UnsetPathNeverReachesTheDriver) {
  FileRef ref(&this->fs_, 32, nullptr);
  EXPECT_STREQ(ref.get_path(), "");
  EXPECT_FALSE(ref.exists());
  EXPECT_EQ(this->fs_.last_error(), FsError::FS_ERROR_INVALID);
  EXPECT_FALSE(ref.open(filesystem::OPEN_READ));
  EXPECT_EQ(ref.remove(), FsError::FS_ERROR_INVALID);
  EXPECT_TRUE(this->fs_.last_stat.empty());
  EXPECT_TRUE(this->fs_.last_open.empty());
  EXPECT_TRUE(this->fs_.last_remove.empty());
}

TEST_F(FileRefTest, OpenAndRemoveUseThePath) {
  FileRef ref(&this->fs_, 32, "/data.bin");
  filesystem::File f = ref.open(filesystem::OPEN_READ);
  EXPECT_TRUE(f);
  EXPECT_EQ(this->fs_.last_open, "/data.bin");
  f.close();
  EXPECT_EQ(ref.remove(), FsError::FS_ERROR_NONE);
  EXPECT_FALSE(ref.exists());
}

TEST_F(FileRefTest, WriteAppendsByDefaultAndReplacesWhenAsked) {
  FileRef ref(&this->fs_, 32, "/out.txt");
  EXPECT_EQ(ref.write("abc", 3, true), FsError::FS_ERROR_NONE);
  EXPECT_EQ(ref.write("def", 3, true), FsError::FS_ERROR_NONE);
  EXPECT_EQ(this->fs_.contents["/out.txt"], "abcdef");
  EXPECT_EQ(ref.write("xy", 2, false), FsError::FS_ERROR_NONE);
  EXPECT_EQ(this->fs_.contents["/out.txt"], "xy");
  // Nothing to write still creates or empties the file
  EXPECT_EQ(ref.write(nullptr, 0, false), FsError::FS_ERROR_NONE);
  EXPECT_EQ(this->fs_.contents["/out.txt"], "");
}

TEST_F(FileRefTest, WriteReportsFailures) {
  FileRef ref(&this->fs_, 32, "/out.txt");
  this->fs_.fail_open = true;
  EXPECT_EQ(ref.write("abc", 3, true), FsError::FS_ERROR_NO_MEDIA);
  this->fs_.fail_open = false;
  this->fs_.fail_write = true;
  EXPECT_EQ(ref.write("abc", 3, true), FsError::FS_ERROR_IO);
  FileRef unset(&this->fs_, 32, nullptr);
  this->fs_.fail_write = false;
  EXPECT_EQ(unset.write("abc", 3, true), FsError::FS_ERROR_INVALID);
}

TEST_F(FileRefTest, WritePrintfFormatsAndCutsLongText) {
  FileRef ref(&this->fs_, 32, "/out.txt");
  EXPECT_EQ(ref.write_printf(true, "%d,%.1f\n", 7, 21.5), FsError::FS_ERROR_NONE);
  EXPECT_EQ(this->fs_.contents["/out.txt"], "7,21.5\n");
  const std::string long_text(FileRef::FORMAT_BUFFER_SIZE + 10, 'x');
  EXPECT_EQ(ref.write_printf(false, "%s", long_text.c_str()), FsError::FS_ERROR_NONE);
  EXPECT_EQ(this->fs_.contents["/out.txt"].size(), FileRef::FORMAT_BUFFER_SIZE - 1);
}

TEST_F(FileRefTest, SetPathAcceptsPartOfTheCurrentPath) {
  FileRef ref(&this->fs_, 32, "/base/log.txt");
  EXPECT_TRUE(ref.set_path(ref.get_path() + 5));
  EXPECT_STREQ(ref.get_path(), "/log.txt");
}

TEST_F(FileRefTest, RenameMovesTheFileAndCanFollowIt) {
  this->fs_.contents["/a.txt"] = "abc";
  FileRef ref(&this->fs_, 32, "/a.txt");
  EXPECT_EQ(ref.rename("/b.txt", false), FsError::FS_ERROR_NONE);
  EXPECT_STREQ(ref.get_path(), "/a.txt");
  EXPECT_EQ(this->fs_.contents["/b.txt"], "abc");
  FileRef moved(&this->fs_, 32, "/b.txt");
  EXPECT_EQ(moved.rename(std::string("/c.txt"), true), FsError::FS_ERROR_NONE);
  EXPECT_STREQ(moved.get_path(), "/c.txt");
  EXPECT_EQ(this->fs_.contents["/c.txt"], "abc");
}

TEST_F(FileRefTest, RenameThatWouldNotFitThePathIsRefused) {
  this->fs_.contents["/a.txt"] = "abc";
  FileRef ref(&this->fs_, 8, "/a.txt");
  EXPECT_EQ(ref.rename("/much-too-long.txt", true), FsError::FS_ERROR_INVALID);
  EXPECT_EQ(this->fs_.contents.count("/much-too-long.txt"), 0u);
  EXPECT_STREQ(ref.get_path(), "/a.txt");
}

TEST_F(FileRefTest, CopyMakesAnEqualFile) {
  std::string data;
  for (size_t i = 0; i < 3 * FileRef::COPY_BUFFER_SIZE + 7; i++)
    data.push_back(static_cast<char>(i));
  this->fs_.contents["/src.bin"] = data;
  this->fs_.contents["/dst.bin"] = "old contents";
  FileRef ref(&this->fs_, 32, "/src.bin");
  EXPECT_EQ(ref.copy_to("/dst.bin"), FsError::FS_ERROR_NONE);
  EXPECT_EQ(this->fs_.contents["/dst.bin"], data);
  EXPECT_EQ(ref.copy_to("/src.bin"), FsError::FS_ERROR_INVALID);
  EXPECT_EQ(this->fs_.contents["/src.bin"], data);
  FileRef missing(&this->fs_, 32, "/missing");
  EXPECT_EQ(missing.copy_to("/dst.bin"), FsError::FS_ERROR_NOT_FOUND);
  EXPECT_EQ(this->fs_.contents["/dst.bin"], data);
}

TEST_F(FileRefTest, MakeDirectoriesCreatesEachLevel) {
  FileRef ref(&this->fs_, 32, "/a/b/c.txt");
  EXPECT_EQ(ref.make_directories(true), FsError::FS_ERROR_NONE);
  EXPECT_TRUE(this->fs_.entries["/a"].is_dir);
  EXPECT_TRUE(this->fs_.entries["/a/b"].is_dir);
  EXPECT_EQ(this->fs_.entries.count("/a/b/c.txt"), 0u);
  // Existing directories are not an error
  EXPECT_EQ(ref.make_directories(false), FsError::FS_ERROR_NONE);
  EXPECT_TRUE(this->fs_.entries["/a/b/c.txt"].is_dir);
}

TEST_F(FileRefTest, MakeDirectoriesStopsAtAFileInTheWay) {
  this->fs_.contents["/a"] = "a file";
  EXPECT_EQ(FileRef(&this->fs_, 32, "/a/b").make_directories(false), FsError::FS_ERROR_NOT_DIR);
  EXPECT_EQ(FileRef(&this->fs_, 32, "/a/b").make_directories(true), FsError::FS_ERROR_NOT_DIR);
  EXPECT_EQ(FileRef(&this->fs_, 32, "/a").make_directories(false), FsError::FS_ERROR_NOT_DIR);
  EXPECT_FALSE(this->fs_.entries["/a"].is_dir);
}

}  // namespace esphome::file::testing
