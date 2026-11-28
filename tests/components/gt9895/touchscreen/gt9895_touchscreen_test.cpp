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
    this->bus.set_firmware(0x01020304);
    this->bus.set_runtime_info({1, 2, 0, 3, 1});
    this->hub.set_i2c_bus(&this->bus);
  }

  // Runs one pass of update_touches() as the base class loop() does
  void read_report() {
    this->hub.skip_update_ = false;
    this->hub.store_.touched = false;
    this->hub.update_touches();
  }

  MemoryBus bus;
  TestableGT9895 hub;
};

TEST_F(GT9895TouchscreenTest, SetupReadsTheFirmwareAndTouchAddress) {
  this->hub.setup();
  EXPECT_FALSE(this->hub.is_failed());
  EXPECT_STREQ(this->hub.product_id_, "GT9895");
  EXPECT_EQ(this->hub.firmware_version_, 0x01020304u);
  EXPECT_EQ(this->hub.touch_data_address_, TOUCH_ADDRESS);
}

TEST_F(GT9895TouchscreenTest, SetupWithAnInterruptReadsAPendingReport) {
  InternalGPIOPin pin;
  this->hub.set_interrupt_pin(&pin);
  this->hub.setup();
  EXPECT_TRUE(this->hub.store_.init);
  EXPECT_TRUE(this->hub.store_.touched);
}

TEST_F(GT9895TouchscreenTest, SetupFailsOnABadFirmwareChecksum) {
  this->bus.blocks[GT9895_REG_FW_VERSION][0] ^= 1;
  this->hub.setup();
  EXPECT_TRUE(this->hub.is_failed());
}

TEST_F(GT9895TouchscreenTest, SetupFailsOnABadRuntimeInfoChecksum) {
  this->bus.blocks[GT9895_REG_RUNTIME_INFO][40] ^= 1;
  this->hub.setup();
  EXPECT_TRUE(this->hub.is_failed());
}

TEST_F(GT9895TouchscreenTest, SetupFailsWhenTheArraysOverrunTheRuntimeInfo) {
  this->bus.set_runtime_info({20, 20, 20, 20, 20});
  auto &info = this->bus.blocks[GT9895_REG_RUNTIME_INFO];
  info.resize(134);
  put_le16(&info[0], info.size());
  MemoryBus::put_checksum(info, 0, info.size() - GT9895_CHECKSUM_SIZE);
  this->hub.setup();
  EXPECT_TRUE(this->hub.is_failed());
}

TEST_F(GT9895TouchscreenTest, SetupFailsOnAShortRuntimeInfoLength) {
  put_le16(&this->bus.blocks[GT9895_REG_RUNTIME_INFO][0], 40);
  this->hub.setup();
  EXPECT_TRUE(this->hub.is_failed());
}

TEST_F(GT9895TouchscreenTest, SetupFailsWithoutTheChip) {
  this->bus.fail_reads = true;
  this->hub.setup();
  EXPECT_TRUE(this->hub.is_failed());
}

TEST_F(GT9895TouchscreenTest, ReadsContactsBeyondTheFirstRead) {
  this->hub.setup();
  this->bus.set_report(GT9895_EVENT_TOUCH, {{0, 10, 20, 30}, {1, 11, 21, 31}, {2, 12, 22, 32}, {3, 13, 23, 33}});
  this->read_report();
  EXPECT_FALSE(this->hub.skip_update_);
  ASSERT_EQ(this->hub.touches_.size(), 4u);
  EXPECT_EQ(this->hub.touches_[3].x_raw, 13);
  EXPECT_EQ(this->hub.touches_[3].y_raw, 23);
  EXPECT_EQ(this->hub.touches_[3].z_raw, 33);
  EXPECT_EQ(this->bus.blocks[TOUCH_ADDRESS][0], 0);
}

TEST_F(GT9895TouchscreenTest, KeepsTheTouchesWhenNoReportIsPending) {
  this->hub.setup();
  this->bus.set_report(0, {});
  this->read_report();
  EXPECT_TRUE(this->hub.skip_update_);
  EXPECT_TRUE(this->bus.writes.empty());
}

TEST_F(GT9895TouchscreenTest, ReportsARelease) {
  this->hub.setup();
  this->bus.set_report(GT9895_EVENT_TOUCH, {});
  this->read_report();
  EXPECT_FALSE(this->hub.skip_update_);
  EXPECT_TRUE(this->hub.touches_.empty());
}

TEST_F(GT9895TouchscreenTest, SkipsAndClearsAReportWithoutATouchEvent) {
  this->hub.setup();
  this->bus.set_report(0x10, {});
  this->read_report();
  EXPECT_TRUE(this->hub.skip_update_);
  EXPECT_EQ(this->bus.blocks[TOUCH_ADDRESS][0], 0);
}

TEST_F(GT9895TouchscreenTest, SkipsAndClearsAReportWithABadHeaderChecksum) {
  this->hub.setup();
  this->bus.set_report(GT9895_EVENT_TOUCH, {{0, 10, 20, 30}})[6] ^= 1;
  this->read_report();
  EXPECT_TRUE(this->hub.skip_update_);
  EXPECT_TRUE(this->hub.touches_.empty());
  EXPECT_EQ(this->bus.blocks[TOUCH_ADDRESS][0], 0);
}

TEST_F(GT9895TouchscreenTest, SkipsAndClearsAReportWithABadContactChecksum) {
  this->hub.setup();
  this->bus.set_report(GT9895_EVENT_TOUCH, {{0, 10, 20, 30}, {1, 11, 21, 31}, {2, 12, 22, 32}})[10] ^= 1;
  this->read_report();
  EXPECT_TRUE(this->hub.skip_update_);
  EXPECT_TRUE(this->hub.touches_.empty());
  EXPECT_EQ(this->bus.blocks[TOUCH_ADDRESS][0], 0);
}

TEST_F(GT9895TouchscreenTest, ReadsAgainAfterAFailedRead) {
  this->hub.setup();
  this->hub.store_.init = true;
  this->bus.set_report(GT9895_EVENT_TOUCH, {{0, 10, 20, 30}});
  this->bus.fail_reads = true;
  this->read_report();
  EXPECT_TRUE(this->hub.skip_update_);
  EXPECT_TRUE(this->hub.store_.touched);
  EXPECT_TRUE(this->hub.status_has_warning());
}

TEST_F(GT9895TouchscreenTest, DeliversTheContactsWhenTheClearFails) {
  this->hub.setup();
  this->hub.store_.init = true;
  this->bus.set_report(GT9895_EVENT_TOUCH, {{0, 10, 20, 30}});
  this->bus.fail_writes = true;
  this->read_report();
  EXPECT_FALSE(this->hub.skip_update_);
  EXPECT_EQ(this->hub.touches_.size(), 1u);
  EXPECT_TRUE(this->hub.store_.touched);
  EXPECT_TRUE(this->hub.status_has_warning());
}

}  // namespace esphome::gt9895::testing
