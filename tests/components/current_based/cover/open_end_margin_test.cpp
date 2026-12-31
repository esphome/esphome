#include "../common.h"

namespace esphome::current_based::testing {

// Opening takes 10 s and stops 1 s before the end switch, so the position covers the first 9 s
class CurrentBasedCoverOpenEndMarginTest : public CurrentBasedCoverRunTest {
 protected:
  void SetUp() override {
    CurrentBasedCoverRunTest::SetUp();
    this->cover_.set_open_end_margin(1000, 3);
    this->cover_.set_direction_change_wait_time(0);
  }

  void open_() {
    this->start_(COVER_OPERATION_OPENING);
    this->set_currents_(0.6f, 0.0f);
  }

  void reach_the_end_() {
    this->open_();
    this->tick_(1000);
    this->set_currents_(0.0f, 0.0f);
    this->tick_(10);
    EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
    EXPECT_EQ(this->cover_.position, COVER_OPEN);
  }

  void close_for_(uint32_t ms) {
    this->start_(COVER_OPERATION_CLOSING);
    this->set_currents_(0.0f, 0.6f);
    this->tick_(ms);
    this->cover_.make_call().set_command_stop().perform();
  }

  // Opens from `ms` before the early stop and expects to stop there
  void expect_early_stop_(uint32_t ms) {
    this->open_();
    this->tick_(ms - 100);
    EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_OPENING);
    EXPECT_LT(this->cover_.position, COVER_OPEN);
    this->tick_(150);
    EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
    EXPECT_EQ(this->cover_.position, COVER_OPEN);
    EXPECT_FALSE(relays.open);
  }
};

TEST_F(CurrentBasedCoverOpenEndMarginTest, FirstRunGoesToTheEndSwitch) {
  this->open_();
  this->tick_(9900);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_OPENING);
  EXPECT_EQ(this->cover_.position, COVER_OPEN);
  this->set_currents_(0.0f, 0.0f);
  this->tick_(100);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
}

TEST_F(CurrentBasedCoverOpenEndMarginTest, StopsEarlyUntilAReferenceRunIsDue) {
  this->reach_the_end_();
  // The first second only leads from the end switch back to the early stop
  this->close_for_(4000);
  EXPECT_NEAR(this->cover_.position, 1.0f - 3.0f / 9.0f, 0.01f);
  this->expect_early_stop_(3000);
  this->close_for_(3000);
  EXPECT_NEAR(this->cover_.position, 1.0f - 3.0f / 9.0f, 0.01f);
  this->expect_early_stop_(3000);

  this->close_for_(3000);
  this->open_();
  this->tick_(3900);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_OPENING);
  this->set_currents_(0.0f, 0.0f);
  this->tick_(100);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);

  this->close_for_(4000);
  this->expect_early_stop_(3000);
}

TEST_F(CurrentBasedCoverOpenEndMarginTest, EndSwitchReachedBeforeTheEarlyStopIsAReference) {
  this->reach_the_end_();
  this->close_for_(4000);
  this->expect_early_stop_(3000);
  this->close_for_(3000);
  this->reach_the_end_();
  // Two early stops follow again
  this->close_for_(4000);
  this->expect_early_stop_(3000);
  this->close_for_(3000);
  this->expect_early_stop_(3000);
}

// Neither another open command during the run nor one at the early stop counts as a run
TEST_F(CurrentBasedCoverOpenEndMarginTest, RepeatedOpenCommandDoesNotCount) {
  this->reach_the_end_();
  this->close_for_(4000);
  this->expect_early_stop_(3000);
  this->close_for_(3000);
  this->open_();
  this->tick_(1000);
  this->open_();
  this->tick_(1900);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_OPENING);
  this->tick_(150);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
  this->open_();
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
}

// A stopped reference run is still due, and the way past the early stop is not lost
TEST_F(CurrentBasedCoverOpenEndMarginTest, StoppedReferenceRunIsStillDue) {
  this->cover_.position = 1.0f - 1.0f / 9.0f;
  this->open_();
  this->tick_(1500);
  this->cover_.make_call().set_command_stop().perform();
  EXPECT_EQ(this->cover_.position, COVER_OPEN);
  this->close_for_(1500);
  EXPECT_NEAR(this->cover_.position, 1.0f - 1.0f / 9.0f, 0.01f);
  this->open_();
  this->tick_(1500);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_OPENING);
}

TEST_F(CurrentBasedCoverOpenEndMarginTest, ClosingStillGoesToTheEndSwitch) {
  this->reach_the_end_();
  this->start_(COVER_OPERATION_CLOSING);
  this->set_currents_(0.0f, 0.6f);
  this->tick_(11000);
  EXPECT_EQ(this->cover_.position, COVER_CLOSED);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_CLOSING);
  this->set_currents_(0.0f, 0.0f);
  this->tick_(10);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
}

// Another cover of the same device may use the option
TEST_F(CurrentBasedCoverRunTest, WithoutMarginEveryRunGoesToTheEndSwitch) {
  this->start_(COVER_OPERATION_OPENING);
  this->set_currents_(0.6f, 0.0f);
  this->tick_(9000);
  EXPECT_EQ(this->cover_.position, COVER_OPEN);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_OPENING);
}

// At the end switch the cover is still shown as open during the first second of closing
TEST_F(CurrentBasedCoverOpenEndMarginTest, OpenCommandRightAfterTheStartOfClosingStops) {
  this->reach_the_end_();
  this->start_(COVER_OPERATION_CLOSING);
  this->set_currents_(0.0f, 0.6f);
  this->tick_(900);
  EXPECT_EQ(this->cover_.position, COVER_OPEN);
  this->start_(COVER_OPERATION_OPENING);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
  EXPECT_FALSE(relays.close);
}

TEST_F(CurrentBasedCoverOpenEndMarginTest, RollbackNearTheOpenEndGoesToTheEndSwitch) {
  this->reach_the_end_();
  this->start_(COVER_OPERATION_CLOSING);
  this->set_currents_(0.0f, 1.0f);
  this->tick_(600);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
  run_scheduler(10);
  this->set_currents_(0.6f, 0.0f);
  this->tick_(300);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_OPENING);
  this->tick_(300);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_OPENING);
  this->set_currents_(0.0f, 0.0f);
  this->tick_(10);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
}

TEST_F(CurrentBasedCoverOpenEndMarginTest, ToggleNearTheOpenEndGoesToTheEndSwitch) {
  this->reach_the_end_();
  this->close_for_(600);
  this->cover_.make_call().set_command_toggle().perform();
  this->set_currents_(0.6f, 0.0f);
  this->tick_(300);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_OPENING);
}

// No end switch was reached, so the position was not set again
TEST_F(CurrentBasedCoverOpenEndMarginTest, MaxDurationDuringAReferenceRunLeavesItDue) {
  this->cover_.set_max_duration(6000);
  this->open_();
  this->tick_(6100);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
  this->close_for_(3000);
  this->open_();
  this->tick_(3500);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_OPENING);
}

}  // namespace esphome::current_based::testing
