#include <gtest/gtest.h>

#include <cstring>
#include <regex>
#include <string>

#include "esphome/components/file/file_log.h"
#include "esphome/core/log.h"
#include "fake_fs.h"

namespace esphome::file::testing {

static constexpr uint32_t SYNC_INTERVAL_MS = 10000;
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
  FileLog log(&this->ref_, ESPHOME_LOG_LEVEL_DEBUG, 0, SYNC_INTERVAL_MS);
  this->log_line_(log, COLORED_LINE);
  this->log_line_(log, COLORED_LINE);
  log.sync();
  const std::string &text = this->fs_.contents["/log.txt"];
  EXPECT_TRUE(std::regex_match(text, std::regex(R"((\d+\.\d{3} \[D\]\[tag:012\]: hello\n){2})"))) << text;
}

TEST_F(FileLogTest, WritesLinesOnlyAtTheSync) {
  FileLog log(&this->ref_, ESPHOME_LOG_LEVEL_DEBUG, 0, SYNC_INTERVAL_MS);
  this->log_line_(log, "line");
  EXPECT_EQ(this->fs_.contents["/log.txt"], "");
  log.sync();
  EXPECT_NE(this->fs_.contents["/log.txt"].find("line\n"), std::string::npos);
  EXPECT_EQ(this->fs_.syncs, 1);
}

TEST_F(FileLogTest, WritesAFullBufferAtOnce) {
  FileLog log(&this->ref_, ESPHOME_LOG_LEVEL_DEBUG, 0, SYNC_INTERVAL_MS);
  const std::string body(FileLog::BUFFER_SIZE / 2, 'x');
  for (int i = 0; i != 3; i++)
    this->log_line_(log, body.c_str());
  EXPECT_GE(this->fs_.contents["/log.txt"].size(), FileLog::BUFFER_SIZE);
  EXPECT_EQ(this->fs_.syncs, 0);
  log.sync();
  size_t lines = 0;
  for (size_t pos = 0; (pos = this->fs_.contents["/log.txt"].find(body + "\n", pos)) != std::string::npos; pos++)
    lines++;
  EXPECT_EQ(lines, 3u);
}

TEST_F(FileLogTest, WritesTheLinesAtShutdown) {
  FileLog log(&this->ref_, ESPHOME_LOG_LEVEL_DEBUG, 0, SYNC_INTERVAL_MS);
  this->log_line_(log, "last");
  log.on_shutdown();
  EXPECT_NE(this->fs_.contents["/log.txt"].find("last\n"), std::string::npos);
}

TEST_F(FileLogTest, SkipsLinesAboveTheLevel) {
  FileLog log(&this->ref_, ESPHOME_LOG_LEVEL_INFO, 0, SYNC_INTERVAL_MS);
  this->log_line_(log, "debug", ESPHOME_LOG_LEVEL_DEBUG);
  this->log_line_(log, "info", ESPHOME_LOG_LEVEL_INFO);
  log.sync();
  EXPECT_EQ(this->fs_.contents["/log.txt"].find("debug"), std::string::npos);
  EXPECT_NE(this->fs_.contents["/log.txt"].find("info"), std::string::npos);
}

TEST_F(FileLogTest, RedactsSecrets) {
  FileLog log(&this->ref_, ESPHOME_LOG_LEVEL_DEBUG, 0, SYNC_INTERVAL_MS);
  this->log_line_(log, "key=" LOG_SECRET("hunter2") " done");
  log.sync();
  const std::string &text = this->fs_.contents["/log.txt"];
  EXPECT_EQ(text.find("hunter2"), std::string::npos);
  EXPECT_NE(text.find("key=[redacted] done\n"), std::string::npos) << text;
}

TEST_F(FileLogTest, LongLinesAreWrittenWhole) {
  FileLog log(&this->ref_, ESPHOME_LOG_LEVEL_DEBUG, 0, SYNC_INTERVAL_MS);
  const std::string body(3 * FileLog::BUFFER_SIZE + 5, 'x');
  this->log_line_(log, body.c_str());
  log.sync();
  const std::string &text = this->fs_.contents["/log.txt"];
  EXPECT_NE(text.find(body + "\n"), std::string::npos);
}

TEST_F(FileLogTest, KeepsThePreviousLogAtMaxSize) {
  this->fs_.contents["/log.txt"] = std::string(100, 'o');
  FileLog log(&this->ref_, ESPHOME_LOG_LEVEL_DEBUG, 100, SYNC_INTERVAL_MS);
  this->log_line_(log, "first");
  log.sync();
  EXPECT_EQ(this->fs_.contents["/log.txt.1"], std::string(100, 'o'));
  EXPECT_NE(this->fs_.contents["/log.txt"].find("first\n"), std::string::npos);
  this->log_line_(log, "second");
  log.sync();
  EXPECT_NE(this->fs_.contents["/log.txt"].find("second\n"), std::string::npos);
}

TEST_F(FileLogTest, RotatesWithLinesNotYetWritten) {
  FileLog log(&this->ref_, ESPHOME_LOG_LEVEL_DEBUG, 1024, SYNC_INTERVAL_MS);
  const std::string body(300, 'x');
  for (int i = 0; i != 4; i++)
    this->log_line_(log, body.c_str());
  this->log_line_(log, "after");
  log.sync();
  EXPECT_NE(this->fs_.contents["/log.txt.1"].find(body + "\n"), std::string::npos);
  EXPECT_EQ(this->fs_.contents["/log.txt.1"].find("after"), std::string::npos);
  EXPECT_NE(this->fs_.contents["/log.txt"].find("after\n"), std::string::npos);
}

TEST_F(FileLogTest, OpensTheFileAgainAfterAFailure) {
  FileLog log(&this->ref_, ESPHOME_LOG_LEVEL_DEBUG, 0, SYNC_INTERVAL_MS);
  this->fs_.fail_write = true;
  this->log_line_(log, "lost");
  log.sync();
  EXPECT_TRUE(log.status_has_warning());
  this->fs_.fail_write = false;
  this->fs_.fail_open = true;
  this->log_line_(log, "lost too");
  log.sync();
  this->fs_.fail_open = false;
  this->log_line_(log, "kept");
  log.sync();
  EXPECT_FALSE(log.status_has_warning());
  const std::string &text = this->fs_.contents["/log.txt"];
  EXPECT_EQ(text.find("lost"), std::string::npos);
  EXPECT_NE(text.find("kept\n"), std::string::npos);
}

TEST_F(FileLogTest, CreatesTheDirectoryForTheLog) {
  FileRef ref(&this->fs_, 32, "/logs/day/esphome.log");
  FileLog log(&ref, ESPHOME_LOG_LEVEL_DEBUG, 0, SYNC_INTERVAL_MS);
  this->log_line_(log, "line");
  log.sync();
  EXPECT_TRUE(this->fs_.entries["/logs/day"].is_dir);
  EXPECT_NE(this->fs_.contents["/logs/day/esphome.log"].find("line\n"), std::string::npos);
}

TEST_F(FileLogTest, FollowsAPathChange) {
  FileLog log(&this->ref_, ESPHOME_LOG_LEVEL_DEBUG, 0, SYNC_INTERVAL_MS);
  this->log_line_(log, "before");
  ASSERT_TRUE(this->ref_.set_path("/new.txt"));
  EXPECT_NE(this->fs_.contents["/log.txt"].find("before\n"), std::string::npos);
  this->log_line_(log, "after set_path");
  log.sync();
  EXPECT_EQ(this->fs_.contents["/log.txt"].find("after"), std::string::npos);
  EXPECT_NE(this->fs_.contents["/new.txt"].find("after set_path\n"), std::string::npos);
  ASSERT_EQ(this->ref_.rename("/moved.txt", true), filesystem::FsError::FS_ERROR_NONE);
  this->log_line_(log, "after rename");
  log.sync();
  const std::string &text = this->fs_.contents["/moved.txt"];
  EXPECT_NE(text.find("after set_path\n"), std::string::npos);
  EXPECT_NE(text.find("after rename\n"), std::string::npos);
}

TEST_F(FileLogTest, ClosesTheLogForChangesToTheFile) {
  FileLog log(&this->ref_, ESPHOME_LOG_LEVEL_DEBUG, 0, SYNC_INTERVAL_MS);
  this->log_line_(log, "first");
  EXPECT_EQ(this->ref_.copy_to("/backup.txt"), filesystem::FsError::FS_ERROR_NONE);
  EXPECT_NE(this->fs_.contents["/backup.txt"].find("first\n"), std::string::npos);
  EXPECT_EQ(this->ref_.write("marker\n", 7, true), filesystem::FsError::FS_ERROR_NONE);
  this->log_line_(log, "second");
  log.sync();
  EXPECT_NE(this->fs_.contents["/log.txt"].find("marker\n"), std::string::npos);
  EXPECT_NE(this->fs_.contents["/log.txt"].find("second\n"), std::string::npos);
  EXPECT_EQ(this->ref_.remove(), filesystem::FsError::FS_ERROR_NONE);
  this->log_line_(log, "third");
  log.sync();
  EXPECT_EQ(this->fs_.contents["/log.txt"].find("second"), std::string::npos);
}

TEST_F(FileLogTest, SyncsOnlyAfterAWrite) {
  FileLog log(&this->ref_, ESPHOME_LOG_LEVEL_DEBUG, 0, SYNC_INTERVAL_MS);
  log.sync();
  EXPECT_EQ(this->fs_.syncs, 0);
  this->log_line_(log, "line");
  log.sync();
  log.sync();
  EXPECT_EQ(this->fs_.syncs, 1);
}

TEST_F(FileLogTest, FailedSyncSetsAWarningAndIsRetried) {
  FileLog log(&this->ref_, ESPHOME_LOG_LEVEL_DEBUG, 0, SYNC_INTERVAL_MS);
  this->log_line_(log, "line");
  this->fs_.fail_sync = true;
  log.sync();
  EXPECT_TRUE(log.status_has_warning());
  this->fs_.fail_sync = false;
  log.sync();
  EXPECT_FALSE(log.status_has_warning());
  EXPECT_EQ(this->fs_.syncs, 2);
}

TEST_F(FileLogTest, FailedFullBufferWriteKeepsTheWarning) {
  FileLog log(&this->ref_, ESPHOME_LOG_LEVEL_DEBUG, 0, SYNC_INTERVAL_MS);
  const std::string body(FileLog::BUFFER_SIZE / 2, 'x');
  for (int i = 0; i != 2; i++)
    this->log_line_(log, body.c_str());
  ASSERT_FALSE(this->fs_.contents["/log.txt"].empty());
  this->fs_.fail_write = true;
  for (int i = 0; i != 2; i++)
    this->log_line_(log, body.c_str());
  EXPECT_TRUE(log.status_has_warning());
  this->fs_.fail_write = false;
  log.sync();
  EXPECT_TRUE(log.status_has_warning());
  this->log_line_(log, "kept");
  log.sync();
  EXPECT_FALSE(log.status_has_warning());
  EXPECT_NE(this->fs_.contents["/log.txt"].find("kept\n"), std::string::npos);
}

}  // namespace esphome::file::testing
