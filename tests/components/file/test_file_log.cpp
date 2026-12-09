#include <gtest/gtest.h>

#include <cstring>
#include <regex>
#include <string>

#include "esphome/components/file/file_log.h"
#include "esphome/core/log.h"
#include "fake_fs.h"

namespace esphome::file::testing {

static constexpr char COLORED_LINE[] = "\033[0;36m[D][tag:012]: hello\033[0m";

class FileLogTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->fs_.set_pool_sizes(4, 0);
    this->fs_.call();
  }

  void log_line_(FileLog &log, const char *message, uint8_t level = ESPHOME_LOG_LEVEL_DEBUG) {
    log.on_log(level, "tag", message, strlen(message));
  }

  FakeDisk disk_;
  FakeFs fs_{&disk_};
  FileRef ref_{&fs_, 32, "/log.txt"};
};

TEST_F(FileLogTest, WritesLinesWithUptimeAndNoColor) {
  FileLog log(&this->ref_, ESPHOME_LOG_LEVEL_DEBUG, 0);
  this->log_line_(log, COLORED_LINE);
  this->log_line_(log, COLORED_LINE);
  const std::string &text = this->fs_.contents["/log.txt"];
  EXPECT_TRUE(std::regex_match(text, std::regex(R"((\d+\.\d{3} \[D\]\[tag:012\]: hello\n){2})"))) << text;
}

TEST_F(FileLogTest, SkipsLinesAboveTheLevel) {
  FileLog log(&this->ref_, ESPHOME_LOG_LEVEL_INFO, 0);
  this->log_line_(log, "debug", ESPHOME_LOG_LEVEL_DEBUG);
  this->log_line_(log, "info", ESPHOME_LOG_LEVEL_INFO);
  EXPECT_EQ(this->fs_.contents["/log.txt"].find("debug"), std::string::npos);
  EXPECT_NE(this->fs_.contents["/log.txt"].find("info"), std::string::npos);
}

TEST_F(FileLogTest, RedactsSecrets) {
  FileLog log(&this->ref_, ESPHOME_LOG_LEVEL_DEBUG, 0);
  this->log_line_(log, "key=" LOG_SECRET("hunter2") " done");
  const std::string &text = this->fs_.contents["/log.txt"];
  EXPECT_EQ(text.find("hunter2"), std::string::npos);
  EXPECT_NE(text.find("key=[redacted] done\n"), std::string::npos) << text;
}

TEST_F(FileLogTest, LongLinesAreWrittenWhole) {
  FileLog log(&this->ref_, ESPHOME_LOG_LEVEL_DEBUG, 0);
  const std::string body(3 * LogLineWriter::BUFFER_SIZE + 5, 'x');
  this->log_line_(log, body.c_str());
  const std::string &text = this->fs_.contents["/log.txt"];
  EXPECT_NE(text.find(body + "\n"), std::string::npos);
}

TEST_F(FileLogTest, KeepsThePreviousLogAtMaxSize) {
  this->fs_.contents["/log.txt"] = std::string(100, 'o');
  FileLog log(&this->ref_, ESPHOME_LOG_LEVEL_DEBUG, 100);
  this->log_line_(log, "first");
  EXPECT_EQ(this->fs_.contents["/log.txt.1"], std::string(100, 'o'));
  EXPECT_NE(this->fs_.contents["/log.txt"].find("first\n"), std::string::npos);
  this->log_line_(log, "second");
  EXPECT_NE(this->fs_.contents["/log.txt"].find("second\n"), std::string::npos);
}

TEST_F(FileLogTest, OpensTheFileAgainAfterAFailure) {
  FileLog log(&this->ref_, ESPHOME_LOG_LEVEL_DEBUG, 0);
  this->fs_.fail_write = true;
  this->log_line_(log, "lost");
  this->fs_.fail_write = false;
  this->fs_.fail_open = true;
  this->log_line_(log, "lost too");
  this->fs_.fail_open = false;
  this->log_line_(log, "kept");
  const std::string &text = this->fs_.contents["/log.txt"];
  EXPECT_EQ(text.find("lost"), std::string::npos);
  EXPECT_NE(text.find("kept\n"), std::string::npos);
}

TEST_F(FileLogTest, CreatesTheDirectoryForTheLog) {
  FileRef ref(&this->fs_, 32, "/logs/day/esphome.log");
  FileLog log(&ref, ESPHOME_LOG_LEVEL_DEBUG, 0);
  this->log_line_(log, "line");
  EXPECT_TRUE(this->fs_.entries["/logs/day"].is_dir);
  EXPECT_NE(this->fs_.contents["/logs/day/esphome.log"].find("line\n"), std::string::npos);
}

TEST_F(FileLogTest, FollowsAPathChange) {
  FileLog log(&this->ref_, ESPHOME_LOG_LEVEL_DEBUG, 0);
  this->log_line_(log, "before");
  ASSERT_TRUE(this->ref_.set_path("/new.txt"));
  this->log_line_(log, "after set_path");
  EXPECT_EQ(this->fs_.contents["/log.txt"].find("after"), std::string::npos);
  EXPECT_NE(this->fs_.contents["/new.txt"].find("after set_path\n"), std::string::npos);
  ASSERT_EQ(this->ref_.rename("/moved.txt", true), filesystem::FsError::FS_ERROR_NONE);
  this->log_line_(log, "after rename");
  const std::string &text = this->fs_.contents["/moved.txt"];
  EXPECT_NE(text.find("after set_path\n"), std::string::npos);
  EXPECT_NE(text.find("after rename\n"), std::string::npos);
}

TEST_F(FileLogTest, ClosesTheLogForChangesToTheFile) {
  FileLog log(&this->ref_, ESPHOME_LOG_LEVEL_DEBUG, 0);
  this->log_line_(log, "first");
  EXPECT_EQ(this->ref_.copy_to("/backup.txt"), filesystem::FsError::FS_ERROR_NONE);
  EXPECT_NE(this->fs_.contents["/backup.txt"].find("first\n"), std::string::npos);
  EXPECT_EQ(this->ref_.write("marker\n", 7, true), filesystem::FsError::FS_ERROR_NONE);
  this->log_line_(log, "second");
  EXPECT_NE(this->fs_.contents["/log.txt"].find("marker\n"), std::string::npos);
  EXPECT_NE(this->fs_.contents["/log.txt"].find("second\n"), std::string::npos);
  EXPECT_EQ(this->ref_.remove(), filesystem::FsError::FS_ERROR_NONE);
  this->log_line_(log, "third");
  EXPECT_EQ(this->fs_.contents["/log.txt"].find("second"), std::string::npos);
}

TEST_F(FileLogTest, SyncsOnlyAfterAWrite) {
  FileLog log(&this->ref_, ESPHOME_LOG_LEVEL_DEBUG, 0);
  log.sync();
  EXPECT_EQ(this->fs_.syncs, 0);
  this->log_line_(log, "line");
  log.sync();
  log.sync();
  EXPECT_EQ(this->fs_.syncs, 1);
}

TEST_F(FileLogTest, FailedSyncSetsAWarningAndIsRetried) {
  FileLog log(&this->ref_, ESPHOME_LOG_LEVEL_DEBUG, 0);
  this->log_line_(log, "line");
  this->fs_.fail_sync = true;
  log.sync();
  EXPECT_TRUE(log.status_has_warning());
  this->fs_.fail_sync = false;
  log.sync();
  EXPECT_FALSE(log.status_has_warning());
  EXPECT_EQ(this->fs_.syncs, 2);
}

}  // namespace esphome::file::testing
