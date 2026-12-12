#include <gtest/gtest.h>

#include "esphome/components/gt9895/touchscreen/gt9895_touchscreen.h"
#include "../common.h"

namespace esphome::gt9895::testing {

class TestableGT9895 : public GT9895Touchscreen {
 public:
  using GT9895Touchscreen::firmware_version_;
  using GT9895Touchscreen::product_id_;
  using GT9895Touchscreen::skip_update_;
  using GT9895Touchscreen::store_;
  using GT9895Touchscreen::touch_data_address_;
  using GT9895Touchscreen::touches_;
  using GT9895Touchscreen::update_touches;
};

class GT9895TouchscreenTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->bus_.set_firmware(0x01020304);
    this->bus_.set_runtime_info({1, 2, 0, 3, 1});
    this->hub_.set_i2c_bus(&this->bus_);
  }

  // Runs one pass of update_touches() as the base class loop() does
  void read_report_() {
    this->hub_.skip_update_ = false;
    this->hub_.store_.touched = false;
    this->hub_.update_touches();
  }

  MemoryBus bus_;
  TestableGT9895 hub_;
};

TEST_F(GT9895TouchscreenTest, SetupReadsTheFirmwareAndTouchAddress) {
  this->hub_.setup();
  EXPECT_FALSE(this->hub_.is_failed());
  EXPECT_STREQ(this->hub_.product_id_, "GT9895");
  EXPECT_EQ(this->hub_.firmware_version_, 0x01020304u);
  EXPECT_EQ(this->hub_.touch_data_address_, TOUCH_ADDRESS);
}

TEST_F(GT9895TouchscreenTest, SetupWithAnInterruptReadsAPendingReport) {
  InternalGPIOPin pin;
  this->hub_.set_interrupt_pin(&pin);
  this->hub_.setup();
  EXPECT_TRUE(this->hub_.store_.init);
  EXPECT_TRUE(this->hub_.store_.touched);
}

TEST_F(GT9895TouchscreenTest, SetupReadsALongRuntimeInfoInChunks) {
  this->bus_.max_read = 128;
  this->bus_.set_runtime_info({40, 40, 0, 0, 0});
  this->hub_.setup();
  EXPECT_FALSE(this->hub_.is_failed());
  EXPECT_EQ(this->hub_.touch_data_address_, TOUCH_ADDRESS);
}

TEST_F(GT9895TouchscreenTest, SetupFailsOnABadFirmwareChecksum) {
  this->bus_.blocks[GT9895_REG_FW_VERSION][0] ^= 1;
  this->hub_.setup();
  EXPECT_TRUE(this->hub_.is_failed());
}

TEST_F(GT9895TouchscreenTest, SetupFailsOnABadRuntimeInfoChecksum) {
  this->bus_.blocks[GT9895_REG_RUNTIME_INFO][40] ^= 1;
  this->hub_.setup();
  EXPECT_TRUE(this->hub_.is_failed());
}

TEST_F(GT9895TouchscreenTest, SetupFailsWhenTheArraysOverrunTheRuntimeInfo) {
  this->bus_.set_runtime_info({20, 20, 20, 20, 20});
  auto &info = this->bus_.blocks[GT9895_REG_RUNTIME_INFO];
  info.resize(134);
  put_le16(&info[0], info.size());
  MemoryBus::put_checksum(info, 0, info.size() - GT9895_CHECKSUM_SIZE);
  this->hub_.setup();
  EXPECT_TRUE(this->hub_.is_failed());
}

TEST_F(GT9895TouchscreenTest, SetupFailsOnAShortRuntimeInfoLength) {
  put_le16(&this->bus_.blocks[GT9895_REG_RUNTIME_INFO][0], 40);
  this->hub_.setup();
  EXPECT_TRUE(this->hub_.is_failed());
}

TEST_F(GT9895TouchscreenTest, SetupFailsWithoutTheChip) {
  this->bus_.fail_reads = true;
  this->hub_.setup();
  EXPECT_TRUE(this->hub_.is_failed());
}

TEST_F(GT9895TouchscreenTest, ReadsContactsBeyondTheFirstRead) {
  this->hub_.setup();
  this->bus_.set_report(GT9895_EVENT_TOUCH, {{0, 10, 20, 30}, {1, 11, 21, 31}, {2, 12, 22, 32}, {3, 13, 23, 33}});
  this->read_report_();
  EXPECT_FALSE(this->hub_.skip_update_);
  ASSERT_EQ(this->hub_.touches_.size(), 4u);
  EXPECT_EQ(this->hub_.touches_[3].x_raw, 13);
  EXPECT_EQ(this->hub_.touches_[3].y_raw, 23);
  EXPECT_EQ(this->hub_.touches_[3].z_raw, 33);
  EXPECT_EQ(this->bus_.blocks[TOUCH_ADDRESS][0], 0);
}

TEST_F(GT9895TouchscreenTest, KeepsTheTouchesWhenNoReportIsPending) {
  this->hub_.setup();
  this->bus_.set_report(0, {});
  this->read_report_();
  EXPECT_TRUE(this->hub_.skip_update_);
  EXPECT_TRUE(this->bus_.writes.empty());
}

TEST_F(GT9895TouchscreenTest, ReportsARelease) {
  this->hub_.setup();
  this->bus_.set_report(GT9895_EVENT_TOUCH, {});
  this->read_report_();
  EXPECT_FALSE(this->hub_.skip_update_);
  EXPECT_TRUE(this->hub_.touches_.empty());
}

TEST_F(GT9895TouchscreenTest, SkipsAndClearsAReportWithoutATouchEvent) {
  this->hub_.setup();
  this->bus_.set_report(0x10, {});
  this->read_report_();
  EXPECT_TRUE(this->hub_.skip_update_);
  EXPECT_EQ(this->bus_.blocks[TOUCH_ADDRESS][0], 0);
}

TEST_F(GT9895TouchscreenTest, SkipsAndClearsAReportWithABadHeaderChecksum) {
  this->hub_.setup();
  this->bus_.set_report(GT9895_EVENT_TOUCH, {{0, 10, 20, 30}})[6] ^= 1;
  this->read_report_();
  EXPECT_TRUE(this->hub_.skip_update_);
  EXPECT_TRUE(this->hub_.touches_.empty());
  EXPECT_EQ(this->bus_.blocks[TOUCH_ADDRESS][0], 0);
}

TEST_F(GT9895TouchscreenTest, SkipsAndClearsAReportWithABadContactChecksum) {
  this->hub_.setup();
  this->bus_.set_report(GT9895_EVENT_TOUCH, {{0, 10, 20, 30}, {1, 11, 21, 31}, {2, 12, 22, 32}})[10] ^= 1;
  this->read_report_();
  EXPECT_TRUE(this->hub_.skip_update_);
  EXPECT_TRUE(this->hub_.touches_.empty());
  EXPECT_EQ(this->bus_.blocks[TOUCH_ADDRESS][0], 0);
}

TEST_F(GT9895TouchscreenTest, ReadsAgainAfterAFailedRead) {
  this->hub_.setup();
  this->hub_.store_.init = true;
  this->bus_.set_report(GT9895_EVENT_TOUCH, {{0, 10, 20, 30}});
  this->bus_.fail_reads = true;
  this->read_report_();
  EXPECT_TRUE(this->hub_.skip_update_);
  EXPECT_TRUE(this->hub_.store_.touched);
  EXPECT_TRUE(this->hub_.status_has_warning());
}

TEST_F(GT9895TouchscreenTest, ClearsTheWarningWhenNoReportIsPending) {
  this->hub_.setup();
  this->bus_.fail_reads = true;
  this->read_report_();
  EXPECT_TRUE(this->hub_.status_has_warning());
  this->bus_.fail_reads = false;
  this->bus_.set_report(0, {});
  this->read_report_();
  EXPECT_FALSE(this->hub_.status_has_warning());
}

TEST_F(GT9895TouchscreenTest, DeliversTheContactsWhenTheClearFails) {
  this->hub_.setup();
  this->hub_.store_.init = true;
  this->bus_.set_report(GT9895_EVENT_TOUCH, {{0, 10, 20, 30}});
  this->bus_.fail_writes = true;
  this->read_report_();
  EXPECT_FALSE(this->hub_.skip_update_);
  EXPECT_EQ(this->hub_.touches_.size(), 1u);
  EXPECT_TRUE(this->hub_.store_.touched);
  EXPECT_TRUE(this->hub_.status_has_warning());
}

}  // namespace esphome::gt9895::testing
