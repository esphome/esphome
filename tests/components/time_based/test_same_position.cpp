#include <gtest/gtest.h>

#include "esphome/components/time_based/cover/time_based_cover.h"

namespace esphome::time_based::testing {

using cover::COVER_OPERATION_CLOSING;
using cover::COVER_OPERATION_IDLE;
using cover::COVER_OPERATION_OPENING;

class TimeBasedCoverPositionTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->cover_.set_open_duration(10000);
    this->cover_.set_close_duration(10000);
    this->cover_.set_open_action(TriggerTarget<>(ignore));
    this->cover_.set_close_action(TriggerTarget<>(ignore));
    this->cover_.set_stop_action(TriggerTarget<>(ignore));
  }

  static void ignore(TriggerTargetOp op) {}

  cover::CoverOperation request_from_(float position, float target) {
    this->cover_.current_operation = COVER_OPERATION_IDLE;
    this->cover_.position = position;
    this->cover_.make_call().set_position(target).perform();
    return this->cover_.current_operation;
  }

  TimeBasedCover cover_;
};

// A movement ends up to one loop past its target, and Home Assistant sends the position back in whole percent.
TEST_F(TimeBasedCoverPositionTest, StaysWhenAlreadyAtTheRequestedPercent) {
  EXPECT_EQ(this->request_from_(0.4016f, 0.40f), COVER_OPERATION_IDLE);
  EXPECT_EQ(this->request_from_(0.3984f, 0.40f), COVER_OPERATION_IDLE);
  EXPECT_FLOAT_EQ(this->cover_.position, 0.3984f);
}

TEST_F(TimeBasedCoverPositionTest, MovesToTheNextPercent) {
  EXPECT_EQ(this->request_from_(0.40f, 0.41f), COVER_OPERATION_OPENING);
  EXPECT_EQ(this->request_from_(0.40f, 0.39f), COVER_OPERATION_CLOSING);
}

// The ends have to be reached for real, or the cover stays slightly open.
TEST_F(TimeBasedCoverPositionTest, AlwaysMovesToTheEnds) {
  EXPECT_EQ(this->request_from_(0.998f, cover::COVER_OPEN), COVER_OPERATION_OPENING);
  EXPECT_EQ(this->request_from_(0.002f, cover::COVER_CLOSED), COVER_OPERATION_CLOSING);
}

// Passing the requested position on the way to another target must not count as being there.
TEST_F(TimeBasedCoverPositionTest, MovingCoverTakesTheNewTarget) {
  this->cover_.position = 0.402f;
  this->cover_.make_call().set_command_open().perform();
  ASSERT_EQ(this->cover_.current_operation, COVER_OPERATION_OPENING);
  this->cover_.make_call().set_position(0.40f).perform();
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_CLOSING);
}

}  // namespace esphome::time_based::testing
