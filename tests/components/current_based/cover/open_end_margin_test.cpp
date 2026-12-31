#include "../common.h"

namespace esphome::current_based::testing {

// Opening takes 10 s and stops 1 s before the end switch, so the position covers the first 9 s
class CurrentBasedCoverOpenEndMarginTest : public CurrentBasedCoverRunTest {
 protected:
  void SetUp() override {
    CurrentBasedCoverRunTest::SetUp();
    this->cover_.set_open_end_margin(1000, 2);
    this->cover_.set_direction_change_wait_time(0);
  }

  void TearDown() override {
    CoverClockAccess::cancel_early_stop(this->cover_);
    CurrentBasedCoverRunTest::TearDown();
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
    this->close_();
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

  // The same without a loop of the cover, so only the timeout can stop it
  void expect_early_stop_without_loop_(uint32_t ms) {
    this->open_();
    run_scheduler(ms - 20);
    EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_OPENING);
    run_scheduler(40);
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
  this->open_();
  this->tick_(1000);
  this->open_();
  this->tick_(1900);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_OPENING);
  this->tick_(150);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
  this->open_();
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
  // One more early stop is left
  this->close_for_(3000);
  this->expect_early_stop_(3000);
}

// A stop at standstill runs the stop action, but the cover still counts as opened
TEST_F(CurrentBasedCoverOpenEndMarginTest, StopAtStandstillKeepsTheEarlyStop) {
  this->reach_the_end_();
  this->close_for_(4000);
  this->expect_early_stop_(3000);
  const int stops = relays.stops;
  this->cover_.make_call().set_command_stop().perform();
  stop_stops = &this->cover_;
  this->cover_.make_call().set_command_stop().perform();
  stop_stops = nullptr;
  EXPECT_EQ(relays.stops, stops + 2);
  this->open_();
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
  EXPECT_FALSE(relays.open);
  // One more early stop is left
  this->close_for_(3000);
  this->expect_early_stop_(3000);
}

TEST_F(CurrentBasedCoverOpenEndMarginTest, PartialOpeningDoesNotCount) {
  this->reach_the_end_();
  this->close_for_(7000);
  for (float target : {0.5f, 0.6f, 0.7f}) {
    this->cover_.make_call().set_position(target).perform();
    this->set_currents_(0.6f, 0.0f);
    this->tick_(2000);
    EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
  }
  this->cover_.position = 1.0f - 3.0f / 9.0f;
  this->expect_early_stop_(3000);
}

TEST_F(CurrentBasedCoverOpenEndMarginTest, OpenCommandDuringAReferenceRunKeepsItRunning) {
  this->open_();
  this->tick_(9500);
  EXPECT_EQ(this->cover_.position, COVER_OPEN);
  this->open_();
  this->tick_(100);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_OPENING);
  EXPECT_TRUE(relays.open);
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
  this->close_();
  this->tick_(11000);
  EXPECT_EQ(this->cover_.position, COVER_CLOSED);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_CLOSING);
  this->set_currents_(0.0f, 0.0f);
  this->tick_(10);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
}

// Another cover of the same device may use the option
TEST_F(CurrentBasedCoverRunTest, WithoutMarginEveryRunGoesToTheEndSwitch) {
  this->open_();
  this->tick_(9000);
  EXPECT_EQ(this->cover_.position, COVER_OPEN);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_OPENING);
}

// At the end switch the cover is still shown as open during the first second of closing
TEST_F(CurrentBasedCoverOpenEndMarginTest, OpenCommandRightAfterTheStartOfClosingOpensAgain) {
  this->reach_the_end_();
  this->close_();
  this->tick_(900);
  EXPECT_EQ(this->cover_.position, COVER_OPEN);
  this->start_(COVER_OPERATION_OPENING);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_OPENING);
  EXPECT_FALSE(relays.both_on);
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

TEST_F(CurrentBasedCoverOpenEndMarginTest, PositionCloseToOpenIsReachedFromTheEndSwitch) {
  this->reach_the_end_();
  this->close_();
  this->tick_(300);
  this->cover_.make_call().set_position(0.995f).perform();
  this->tick_(300);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_CLOSING);
  this->tick_(600);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
  EXPECT_LT(this->cover_.position, 0.995f);
}

TEST_F(CurrentBasedCoverOpenEndMarginTest, PositionCloseToOpenLeavesTheEndSwitch) {
  this->reach_the_end_();
  this->cover_.make_call().set_position(0.995f).perform();
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_CLOSING);
}

// The stop action and the state callbacks may send the shown position back, which must not start a movement
TEST_F(CurrentBasedCoverOpenEndMarginTest, ShownPositionSentBackDoesNotMoveTheCover) {
  this->cover_.add_on_state_callback([this]() { send_position_back(this->cover_); });
  stop_holds = &this->cover_;
  this->reach_the_end_();
  this->close_();
  this->tick_(500);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_CLOSING);
  this->cover_.make_call().set_command_stop().perform();
  EXPECT_EQ(this->cover_.position, COVER_OPEN);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
  EXPECT_FALSE(this->cancel_start_());
  this->open_();
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_OPENING);
}

TEST_F(CurrentBasedCoverOpenEndMarginTest, RestoredPositionSentBackDoesNotMoveTheCover) {
  this->cover_.setup();  // prepares the storage
  this->cover_.position = COVER_OPEN;
  this->cover_.publish_state();
  this->cover_.position = 0.5f;
  this->cover_.add_on_state_callback([this]() { send_position_back(this->cover_); });
  this->cover_.setup();
  EXPECT_EQ(this->cover_.position, COVER_OPEN);  // restored
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
}

TEST_F(CurrentBasedCoverOpenEndMarginTest, ShownPositionSentBackAfterAMalfunctionDoesNotMoveTheCover) {
  malfunction_holds = &this->cover_;
  this->cover_.set_on_malfunction([]() { send_position_back(*malfunction_holds); });
  this->reach_the_end_();
  this->start_(COVER_OPERATION_CLOSING);
  this->set_currents_(0.6f, 0.0f);
  this->tick_(600);
  EXPECT_EQ(this->cover_.position, COVER_OPEN);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
}

TEST_F(CurrentBasedCoverOpenEndMarginTest, OpenCommandFromEveryStateCallbackEndsAtTheOpenEnd) {
  this->cover_.set_direction_change_wait_time(100);
  this->reach_the_end_();
  this->cover_.add_on_state_callback([this]() { this->start_(COVER_OPERATION_OPENING); });
  this->start_(COVER_OPERATION_CLOSING);
  run_scheduler(110);
  this->set_currents_(0.0f, 0.6f);
  this->tick_(600);
  this->cover_.make_call().set_command_stop().perform();
  this->open_();
  run_scheduler(110);
  this->tick_(600);
  this->set_currents_(0.0f, 0.0f);
  this->tick_(10);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
  EXPECT_EQ(this->cover_.position, COVER_OPEN);
}

TEST_F(CurrentBasedCoverOpenEndMarginTest, OpenCommandResumesAStoppedReferenceRun) {
  this->open_();
  this->tick_(9500);
  this->cover_.make_call().set_command_stop().perform();
  EXPECT_EQ(this->cover_.position, COVER_OPEN);
  this->reach_the_end_();
  this->open_();
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
}

class CurrentBasedCoverRestoredPositionTest : public CurrentBasedCoverOpenEndMarginTest,
                                              public ::testing::WithParamInterface<float> {};

TEST_P(CurrentBasedCoverRestoredPositionTest, FirstOpeningAfterARestartNearTheOpenEndIsAReference) {
  this->cover_.position = GetParam();
  this->open_();
  this->tick_(400);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_OPENING);
}

INSTANTIATE_TEST_SUITE_P(NearTheOpenEnd, CurrentBasedCoverRestoredPositionTest, ::testing::Values(0.995f, 1.0f));

// Without a loop of the component in between, as with a raised loop_interval
TEST_F(CurrentBasedCoverOpenEndMarginTest, EarlyStopDoesNotWaitForTheLoop) {
  this->reach_the_end_();
  this->close_for_(1500);
  this->open_();
  run_scheduler(100);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_OPENING);
  run_scheduler(1000);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
  EXPECT_FALSE(relays.open);
}

TEST_F(CurrentBasedCoverOpenEndMarginTest, EarlyStopOfANewTargetDoesNotWaitForTheLoop) {
  this->reach_the_end_();
  this->close_for_(1400);
  this->cover_.make_call().set_position(0.98f).perform();
  this->set_currents_(0.6f, 0.0f);
  this->start_(COVER_OPERATION_OPENING);
  run_scheduler(1000);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
  EXPECT_EQ(this->cover_.position, COVER_OPEN);
}

// The timeout itself stops the cover at the early stop and counts it
TEST_F(CurrentBasedCoverOpenEndMarginTest, EarlyStopTimeoutStopsAtTheComputedTime) {
  this->reach_the_end_();
  this->close_for_(1500);  // 500 ms below the early stop
  this->expect_early_stop_without_loop_(500);
  this->close_for_(500);
  this->expect_early_stop_without_loop_(500);
  // Both early stops counted, so the next opening is a reference run
  this->close_for_(500);
  this->open_();
  run_scheduler(600);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_OPENING);
}

// The end switch has cut the current since the last loop: this is a reference run, not an early stop
TEST_F(CurrentBasedCoverOpenEndMarginTest, EarlyStopTimeoutTakesTheOpenEndAsAReference) {
  this->reach_the_end_();
  this->close_for_(1200);  // 200 ms below the early stop
  this->cover_.set_start_sensing_delay(50);
  this->open_();
  run_scheduler(100);
  this->set_currents_(0.0f, 0.0f);
  run_scheduler(150);
  this->tick_(0);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
  // Both early stops are left, and the first second only leads back to the early stop
  this->close_for_(4000);
  EXPECT_NEAR(this->cover_.position, 1.0f - 3.0f / 9.0f, 0.01f);
  this->expect_early_stop_(3000);
  this->close_for_(3000);
  this->expect_early_stop_(3000);
}

// The current has changed since the last loop, so the timeout must not take the run as an early stop
class CurrentBasedCoverEarlyStopFaultTest : public CurrentBasedCoverOpenEndMarginTest {
 protected:
  void SetUp() override {
    CurrentBasedCoverOpenEndMarginTest::SetUp();
    this->reach_the_end_();
    this->close_for_(1200);  // 200 ms below the early stop
    this->cover_.set_start_sensing_delay(50);
  }

  void run_into_(float open, float close) {
    this->open_();
    run_scheduler(100);
    this->set_currents_(open, close);
    run_scheduler(150);
    EXPECT_FALSE(relays.open);
  }

  // Not counted: two early stops are left
  void expect_two_early_stops_() {
    this->cover_.position = 1.0f - 3.0f / 9.0f;
    this->expect_early_stop_(3000);
    this->close_for_(3000);
    this->expect_early_stop_(3000);
  }
};

TEST_F(CurrentBasedCoverEarlyStopFaultTest, ObstacleRollsBack) {
  this->run_into_(1.0f, 0.0f);
  EXPECT_TRUE(relays.close);
  this->cover_.make_call().set_command_stop().perform();
  this->expect_two_early_stops_();
}

TEST_F(CurrentBasedCoverEarlyStopFaultTest, MalfunctionIsReported) {
  this->run_into_(0.6f, 0.6f);
  EXPECT_EQ(relays.malfunctions, 1);
  this->expect_two_early_stops_();
}

TEST_F(CurrentBasedCoverEarlyStopFaultTest, MissingReadingIsNotAnEarlyStop) {
  this->run_into_(NAN, 0.0f);
  this->expect_two_early_stops_();
}

TEST_F(CurrentBasedCoverEarlyStopFaultTest, MaxDurationIsNotAnEarlyStop) {
  this->cover_.set_max_duration(150);
  this->run_into_(0.6f, 0.0f);
  this->cover_.set_max_duration(UINT32_MAX);
  this->expect_two_early_stops_();
}

// With these durations the way to the time and back rounds to just below the early stop
TEST_F(CurrentBasedCoverOpenEndMarginTest, EarlyStopIsExactlyOpen) {
  this->cover_.set_open_duration(24000);
  this->cover_.set_close_duration(24000);
  this->cover_.set_open_end_margin(1000, 2);
  this->reach_the_end_();
  this->close_for_(1100);  // 100 ms below the early stop
  this->open_();
  const uint32_t start = millis();
  while (relays.open && millis() - start < 200)
    App.scheduler.call(millis());  // without a pause, so that the timeout is not late
  EXPECT_FALSE(relays.open);
  EXPECT_EQ(this->cover_.position, COVER_OPEN);
}

// Close to the closed end, a repeated close command must not end the run before the end switch
TEST_F(CurrentBasedCoverOpenEndMarginTest, RepeatedCloseCommandKeepsClosing) {
  this->close_();
  this->tick_(9900);
  this->start_(COVER_OPERATION_CLOSING);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_CLOSING);
}

// The cover is still shown as open, but it is held by the obstacle below the end switch
class CurrentBasedCoverObstacleRollbackTest : public CurrentBasedCoverOpenEndMarginTest,
                                              public ::testing::WithParamInterface<float> {};

TEST_P(CurrentBasedCoverObstacleRollbackTest, OpenCommandAfterAnObstacleNearTheOpenEndGoesBack) {
  this->cover_.set_obstacle_rollback(GetParam());
  this->reach_the_end_();
  this->start_(COVER_OPERATION_CLOSING);
  this->set_currents_(0.0f, 1.0f);
  this->tick_(600);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
  EXPECT_EQ(this->cover_.position, COVER_OPEN);
  this->open_();
  this->tick_(400);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_OPENING);
}

INSTANTIATE_TEST_SUITE_P(WithAndWithoutRollback, CurrentBasedCoverObstacleRollbackTest, ::testing::Values(0.1f, 0.0f));

// The same just below the early stop, where the position is still within the tolerance of a command
TEST_F(CurrentBasedCoverOpenEndMarginTest, OpenCommandAfterAnObstacleJustBelowTheEarlyStopGoesBack) {
  this->reach_the_end_();
  this->start_(COVER_OPERATION_CLOSING);
  this->set_currents_(0.0f, 1.0f);
  this->tick_(1050);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
  EXPECT_LT(this->cover_.position, COVER_OPEN);
  EXPECT_GT(this->cover_.position, 0.99f);
  this->open_();
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_OPENING);
}

// The closed end is taken as reached while the cover is still past the early stop
TEST_F(CurrentBasedCoverOpenEndMarginTest, ClosedEndClearsTheWayPastTheEarlyStop) {
  this->reach_the_end_();
  this->start_(COVER_OPERATION_CLOSING);
  this->set_currents_(0.0f, 0.0f);
  this->tick_(600);
  EXPECT_EQ(this->cover_.position, COVER_CLOSED);
  this->open_();
  this->tick_(1000);
  EXPECT_NEAR(this->cover_.position, 1.0f / 9.0f, 0.01f);
}

// The timeout of an opening that was reversed must not check the current of the closing run
TEST_F(CurrentBasedCoverOpenEndMarginTest, EarlyStopTimeoutDoesNotOutliveTheOpening) {
  this->reach_the_end_();
  this->close_for_(1200);
  this->open_();  // the early stop is due after 200 ms
  this->start_(COVER_OPERATION_CLOSING);
  ASSERT_EQ(this->cover_.current_operation, COVER_OPERATION_CLOSING);
  CoverClockAccess::age(this->cover_, 600);  // past start_sensing_delay
  this->set_currents_(0.0f, 0.0f);
  run_scheduler(250);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_CLOSING);
}

// Opening takes 12 s and closing 10 s, but both are equally fast near the open end
class CurrentBasedCoverSlowerOpeningTest : public CurrentBasedCoverOpenEndMarginTest {
 protected:
  void SetUp() override {
    CurrentBasedCoverOpenEndMarginTest::SetUp();
    this->cover_.set_open_duration(12000);
    this->cover_.set_open_end_margin(300, 99);
    this->reach_the_end_();
  }
};

TEST_F(CurrentBasedCoverSlowerOpeningTest, ShortRunsDoNotAddUp) {
  uint32_t up = 0;
  for (int i = 0; i < 5; i++) {
    this->close_for_(1000);
    this->open_();
    while (this->cover_.current_operation != COVER_OPERATION_IDLE) {
      this->tick_(10);
      up += 10;
      ASSERT_LT(up, 10000u);
    }
    EXPECT_EQ(this->cover_.position, COVER_OPEN);
  }
  // The first run leaves 700 ms below the early stop, the others 1000 ms, and opening is only slightly slower here:
  // 720 + 4 * 1032 ms. The ratio of the whole way, 12 to 10, would give 5700 ms.
  EXPECT_NEAR(up, 4850, 60);
}

TEST_F(CurrentBasedCoverSlowerOpeningTest, EarlyStopDoesNotWaitForTheLoop) {
  this->close_for_(3000);
  this->open_();
  run_scheduler(2800);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_OPENING);
  run_scheduler(130);  // due after 2880 ms
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
  EXPECT_EQ(this->cover_.position, COVER_OPEN);
}

TEST_F(CurrentBasedCoverOpenEndMarginTest, SlowerClosingKeepsTheRatio) {
  this->cover_.set_close_duration(12000);
  this->reach_the_end_();
  this->close_for_(6000);  // half of the way
  this->expect_early_stop_(4000);
}

TEST_F(CurrentBasedCoverRunTest, WithoutMarginOpeningIsLinear) {
  this->cover_.set_open_duration(12000);
  this->cover_.position = COVER_CLOSED;
  this->open_();
  this->tick_(6000);
  EXPECT_NEAR(this->cover_.position, 0.5f, 0.002f);
}

TEST_F(CurrentBasedCoverSlowerOpeningTest, CompleteRunTakesTheConfiguredTime) {
  this->close_();
  this->tick_(9900);
  this->set_currents_(0.0f, 0.0f);
  this->tick_(100);
  ASSERT_EQ(this->cover_.position, COVER_CLOSED);
  this->open_();
  this->tick_(6000);
  // x = 54.1% of the way is left after half of the time, from x * (10 s + x * 2 s) = 6 s
  EXPECT_NEAR(this->cover_.position, 0.4727f, 0.002f);
  this->tick_(5650);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_OPENING);
  this->tick_(80);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
}

}  // namespace esphome::current_based::testing
