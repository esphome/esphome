#include <cmath>
#include <vector>

#include "../common.h"
#include "esphome/core/base_automation.h"

namespace esphome::current_based::testing {

// The checks for one direction of movement, run for opening and closing
class CurrentBasedCoverDirectionTest : public CurrentBasedCoverRunTest,
                                       public ::testing::WithParamInterface<CoverOperation> {
 protected:
  bool opening_() const { return GetParam() == COVER_OPERATION_OPENING; }
  CoverOperation reverse_() const { return this->opening_() ? COVER_OPERATION_CLOSING : COVER_OPERATION_OPENING; }

  // Sets the current of the circuit for this direction and of the other circuit
  void set_motor_currents_(float own, float other) {
    this->opening_() ? this->set_currents_(own, other) : this->set_currents_(other, own);
  }

  bool relay_on_() const { return this->opening_() ? relays.open : relays.close; }
};

TEST_P(CurrentBasedCoverDirectionTest, EndIsReachedWhenTheCurrentDrops) {
  this->start_(GetParam());
  this->set_motor_currents_(0.6f, 0.0f);
  this->tick_(1000);
  EXPECT_EQ(this->cover_.current_operation, GetParam());
  EXPECT_TRUE(this->relay_on_());

  this->set_motor_currents_(0.0f, 0.0f);
  this->tick_(100);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
  EXPECT_EQ(this->cover_.position, this->opening_() ? COVER_OPEN : COVER_CLOSED);
  EXPECT_FALSE(this->relay_on_());
}

// NaN is not below the moving threshold, so it must not be taken as the end position
TEST_P(CurrentBasedCoverDirectionTest, MissingReadingStopsWithoutReachingTheEnd) {
  this->start_(GetParam());
  this->set_motor_currents_(0.6f, 0.0f);
  this->tick_(1000);

  this->set_motor_currents_(NAN, 0.0f);
  this->tick_(100);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
  EXPECT_FALSE(this->relay_on_());
  EXPECT_NEAR(this->cover_.position, this->opening_() ? 0.61f : 0.39f, 0.01f);
}

TEST_P(CurrentBasedCoverDirectionTest, CurrentInTheOtherCircuitIsAMalfunction) {
  this->start_(GetParam());
  this->set_motor_currents_(0.6f, 0.6f);
  this->tick_(1000);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
  EXPECT_EQ(relays.malfunctions, 1);
  EXPECT_NEAR(this->cover_.position, this->opening_() ? 0.6f : 0.4f, 0.01f);
}

// During start_sensing_delay the current may still be rising, or the reading may be from before the start
TEST_P(CurrentBasedCoverDirectionTest, CurrentIsNotCheckedDuringStartSensingDelay) {
  this->start_(GetParam());
  this->set_motor_currents_(1.0f, 0.0f);  // above the obstacle threshold
  this->tick_(100);
  EXPECT_EQ(this->cover_.current_operation, GetParam());

  this->set_motor_currents_(0.6f, 0.6f);  // current in the other circuit
  this->tick_(100);
  EXPECT_EQ(this->cover_.current_operation, GetParam());
  EXPECT_EQ(relays.malfunctions, 0);

  this->tick_(400);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
  EXPECT_EQ(relays.malfunctions, 1);
}

TEST_P(CurrentBasedCoverDirectionTest, ObstacleStopsAndSchedulesRollback) {
  this->start_(GetParam());
  this->set_motor_currents_(1.0f, 0.0f);
  this->tick_(1000);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
  EXPECT_FALSE(this->relay_on_());
  EXPECT_TRUE(this->cancel_start_());
}

TEST_P(CurrentBasedCoverDirectionTest, ChangeOfDirectionRunsTheStopActionFirst) {
  this->start_(GetParam());
  EXPECT_TRUE(this->relay_on_());

  this->start_(this->reverse_());
  EXPECT_EQ(relays.stops, 1);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
  EXPECT_FALSE(relays.open || relays.close);

  run_scheduler(400);
  EXPECT_EQ(this->cover_.current_operation, this->reverse_());
  EXPECT_FALSE(this->relay_on_());
  EXPECT_TRUE(relays.open || relays.close);
  EXPECT_EQ(relays.stops, 1);
  EXPECT_FALSE(relays.both_on);
}

TEST_P(CurrentBasedCoverDirectionTest, StopCancelsAWaitingChangeOfDirection) {
  this->start_(GetParam());
  this->start_(this->reverse_());
  this->cover_.make_call().set_command_stop().perform();
  EXPECT_FALSE(this->cancel_start_());
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
  EXPECT_FALSE(relays.open || relays.close);
}

// A command for the current position replaces the waiting start and starts nothing itself
TEST_P(CurrentBasedCoverDirectionTest, WaitingChangeOfDirectionIsShownAsStandstill) {
  CoverOperation shown = COVER_OPERATION_IDLE;
  this->cover_.add_on_state_callback([this, &shown]() { shown = this->cover_.current_operation; });
  this->start_(GetParam());
  this->set_motor_currents_(0.6f, 0.0f);
  this->tick_(1100);
  EXPECT_EQ(shown, GetParam());

  this->start_(this->reverse_());
  this->cover_.make_call().set_position(this->cover_.position).perform();
  EXPECT_FALSE(this->cancel_start_());
  EXPECT_EQ(shown, COVER_OPERATION_IDLE);
}

// The motor must stand still for a moment however the direction changes, but not before it runs on the same way
TEST_P(CurrentBasedCoverDirectionTest, OnlyTheOtherDirectionWaitsAfterAStop) {
  this->start_(GetParam());
  this->cover_.make_call().set_command_stop().perform();
  this->start_(this->reverse_());
  EXPECT_FALSE(relays.open || relays.close);
  EXPECT_TRUE(this->cancel_start_());

  this->start_(GetParam());
  EXPECT_EQ(this->cover_.current_operation, GetParam());
  EXPECT_TRUE(this->relay_on_());
}

// Commands sent in quick succession must not push the start further back each time
TEST_P(CurrentBasedCoverDirectionTest, RepeatedCommandDoesNotExtendTheWait) {
  this->start_(GetParam());
  this->start_(this->reverse_());
  CoverClockAccess::age(this->cover_, 200);
  this->start_(this->reverse_());
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
  run_scheduler(200);
  EXPECT_EQ(this->cover_.current_operation, this->reverse_());
}

TEST_P(CurrentBasedCoverDirectionTest, WaitTimeIsConfigurable) {
  this->cover_.set_direction_change_wait_time(2000);
  this->start_(GetParam());
  this->start_(this->reverse_());
  this->tick_(1800);
  this->start_(this->reverse_());
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
  this->tick_(200);
  this->start_(this->reverse_());
  EXPECT_EQ(this->cover_.current_operation, this->reverse_());
}

// Without a wait time the other direction starts at once, but still after the stop action
TEST_P(CurrentBasedCoverDirectionTest, NoWaitTimeReversesAtOnce) {
  this->cover_.set_direction_change_wait_time(0);
  this->start_(GetParam());
  this->start_(this->reverse_());
  EXPECT_EQ(this->cover_.current_operation, this->reverse_());
  EXPECT_EQ(relays.stops, 1);
  EXPECT_FALSE(relays.both_on);
}

INSTANTIATE_TEST_SUITE_P(BothDirections, CurrentBasedCoverDirectionTest,
                         ::testing::Values(COVER_OPERATION_OPENING, COVER_OPERATION_CLOSING),
                         [](const ::testing::TestParamInfo<CoverOperation> &info) {
                           return info.param == COVER_OPERATION_OPENING ? "Opening" : "Closing";
                         });

// An action that blocks, for example while it sends by radio, counts neither as run time nor as start_sensing_delay
TEST_F(CurrentBasedCoverRunTest, BlockingActionDoesNotCountAsMovement) {
  this->cover_.set_start_sensing_delay(150);
  open_blocks_ms = 200;
  this->start_(COVER_OPERATION_OPENING);
  this->tick_(0);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_OPENING);
  EXPECT_NEAR(this->cover_.position, 0.5f, 0.01f);
}

// The same for a stop action that blocks before the other direction starts
TEST_F(CurrentBasedCoverRunTest, BlockingStopActionDoesNotCountAsMovement) {
  this->cover_.set_start_sensing_delay(150);
  this->cover_.set_direction_change_wait_time(0);
  this->start_(COVER_OPERATION_OPENING);
  stop_blocks_ms = 200;
  this->start_(COVER_OPERATION_CLOSING);
  this->tick_(0);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_CLOSING);
  EXPECT_NEAR(this->cover_.position, 0.5f, 0.01f);
}

// The close command comes from the stop action, after that has blocked
TEST_F(CurrentBasedCoverRunTest, CommandFromABlockingStopActionCountsFromItsStart) {
  this->cover_.set_start_sensing_delay(150);
  this->start_(COVER_OPERATION_CLOSING);
  stop_blocks_ms = 200;
  stop_closes = &this->cover_;
  this->start_(COVER_OPERATION_OPENING);
  stop_closes = nullptr;
  this->tick_(0);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_CLOSING);
  EXPECT_NEAR(this->cover_.position, 0.5f, 0.01f);
}

// The standstill then starts after the time of the current loop, which must not count as a long standstill
TEST_F(CurrentBasedCoverRunTest, BlockingStopActionDoesNotShortenTheWait) {
  this->start_(COVER_OPERATION_OPENING);
  stop_blocks_ms = 20;
  this->start_(COVER_OPERATION_CLOSING);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
  EXPECT_FALSE(relays.close);
  EXPECT_TRUE(this->cancel_start_());
}

// A command for the current position publishes nothing itself, but the cover has stopped
TEST_F(CurrentBasedCoverRunTest, StandstillIsPublishedWhenTheStopActionKeepsThePosition) {
  CoverOperation shown = COVER_OPERATION_IDLE;
  this->cover_.add_on_state_callback([this, &shown]() { shown = this->cover_.current_operation; });
  this->start_(COVER_OPERATION_OPENING);
  EXPECT_EQ(shown, COVER_OPERATION_OPENING);
  stop_holds = &this->cover_;
  this->start_(COVER_OPERATION_CLOSING);
  stop_holds = nullptr;
  EXPECT_EQ(shown, COVER_OPERATION_IDLE);
  EXPECT_FALSE(this->cancel_start_());
}

// NaN compares false with everything: the cover would open and never reach its target
TEST_F(CurrentBasedCoverRunTest, PositionThatIsNotANumberIsIgnored) {
  this->cover_.make_call().set_position(NAN).perform();
  EXPECT_FALSE(relays.open || relays.close);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);

  // The movement goes on to its own target
  this->cover_.make_call().set_position(0.3f).perform();
  this->cover_.make_call().set_position(NAN).perform();
  EXPECT_TRUE(relays.close);
  this->set_currents_(0.0f, 0.6f);
  this->tick_(1000);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_CLOSING);
  this->tick_(1100);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
}

TEST_F(CurrentBasedCoverRunTest, PositionThatIsNotANumberKeepsAWaitingChangeOfDirection) {
  this->start_(COVER_OPERATION_OPENING);
  this->start_(COVER_OPERATION_CLOSING);
  this->cover_.make_call().set_position(NAN).perform();
  EXPECT_TRUE(this->cancel_start_());
}

TEST_F(CurrentBasedCoverRunTest, ToggleStopsAWaitingRollback) {
  this->start_(COVER_OPERATION_OPENING);
  this->set_currents_(1.0f, 0.0f);
  this->tick_(1000);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
  this->cover_.make_call().set_command_toggle().perform();
  EXPECT_FALSE(this->cancel_start_());
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
}

// The cover stands still, but a movement waits for its start: toggle stops, as it does while the cover moves
TEST_F(CurrentBasedCoverRunTest, ToggleStopsAWaitingChangeOfDirection) {
  this->start_(COVER_OPERATION_OPENING);
  this->start_(COVER_OPERATION_CLOSING);
  this->cover_.make_call().set_command_toggle().perform();
  EXPECT_FALSE(this->cancel_start_());
  EXPECT_FALSE(relays.close);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
  // The next one moves again
  this->cover_.make_call().set_command_toggle().perform();
  EXPECT_TRUE(this->cancel_start_());
}

TEST_F(CurrentBasedCoverRunTest, FirstMovementAfterARestartDoesNotWait) {
  LoopBlockingGuard clock{nullptr, nullptr, 100};
  this->cover_.setup();
  this->start_(COVER_OPERATION_CLOSING);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_CLOSING);
}

// A movement from on_boot may end before setup(): the motor must still stand still before it reverses
TEST_F(CurrentBasedCoverRunTest, SetupKeepsTheTimeOfAnEarlierStop) {
  this->start_(COVER_OPERATION_OPENING);
  this->cover_.make_call().set_command_stop().perform();
  this->cover_.setup();
  this->start_(COVER_OPERATION_CLOSING);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
  EXPECT_TRUE(this->cancel_start_());
}

// A relay may be on although the cover stands still, for example after a restart
TEST_F(CurrentBasedCoverRunTest, StopAtStandstillRunsTheStopAction) {
  relays.open = true;
  this->cover_.make_call().set_command_stop().perform();
  EXPECT_FALSE(relays.open);
  EXPECT_EQ(relays.stops, 1);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
}

TEST_F(CurrentBasedCoverRunTest, StopFromTheStopActionDoesNotRepeatIt) {
  stop_stops = &this->cover_;
  this->cover_.make_call().set_command_stop().perform();
  stop_stops = nullptr;
  EXPECT_EQ(relays.stops, 1);
}

static Automation<> *stop_automation;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

// The same with a delay before the stop, so that the stop comes after the trigger has returned
TEST_F(CurrentBasedCoverRunTest, DelayedStopFromTheStopActionDoesNotRepeatIt) {
  int runs = 0;
  LambdaAction<> count([&runs]() { runs++; });
  DelayAction<> wait;
  wait.set_delay([]() -> uint32_t { return 20; });
  LambdaAction<> stop([this]() { this->cover_.make_call().set_command_stop().perform(); });
  Automation<> automation;
  automation.add_actions({&count, &wait, &stop});
  stop_automation = &automation;
  this->cover_.set_stop_action(TriggerTarget<>(trigger_target_automation<&stop_automation>));

  this->cover_.make_call().set_command_stop().perform();
  run_scheduler(200);
  EXPECT_EQ(runs, 1);
  EXPECT_FALSE(automation.is_running());
  // Also after a movement
  this->start_(COVER_OPERATION_OPENING);
  this->cover_.make_call().set_command_stop().perform();
  run_scheduler(200);
  EXPECT_EQ(runs, 2);
  automation.stop();
}

// The stop may have ended a movement the cover did not know of: a change from the last known direction waits again
TEST_F(CurrentBasedCoverRunTest, StopAtStandstillStartsTheWaitAgain) {
  this->start_(COVER_OPERATION_OPENING);
  this->cover_.make_call().set_command_stop().perform();
  run_scheduler(400);
  LoopBlockingGuard clock{nullptr, nullptr, millis()};
  this->cover_.make_call().set_command_stop().perform();
  this->start_(COVER_OPERATION_CLOSING);
  EXPECT_FALSE(relays.close);
  EXPECT_TRUE(this->cancel_start_());
}

// The way back from an obstacle is a change of direction too
TEST_F(CurrentBasedCoverRunTest, RollbackWaitsForTheConfiguredTime) {
  this->cover_.set_direction_change_wait_time(60000);
  this->start_(COVER_OPERATION_OPENING);
  this->set_currents_(1.0f, 0.0f);
  this->tick_(600);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
  run_scheduler(400);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
  EXPECT_TRUE(this->cancel_start_());
}

// The stop action of a change of direction may itself send a command. Closing again starts at once, as the motor does
// not reverse, and replaces the change of direction.
TEST_F(CurrentBasedCoverRunTest, StopActionMayCommandDuringChangeOfDirection) {
  this->start_(COVER_OPERATION_CLOSING);
  stop_closes = &this->cover_;

  this->start_(COVER_OPERATION_OPENING);
  stop_closes = nullptr;
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_CLOSING);
  EXPECT_EQ(relays.stops, 1);
  EXPECT_TRUE(relays.close);
  EXPECT_FALSE(relays.both_on);
  EXPECT_FALSE(this->cancel_start_());
}

// The close command from the stop action owns the movement, so a later stop reaches the close action
TEST_F(CurrentBasedCoverRunTest, CommandFromTheStopActionOwnsTheMovement) {
  this->start_(COVER_OPERATION_CLOSING);
  stop_closes = &this->cover_;
  this->start_(COVER_OPERATION_OPENING);
  stop_closes = nullptr;
  EXPECT_EQ(relays.close_stopped, 1);  // the first closing movement

  this->cover_.make_call().set_command_stop().perform();
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
  EXPECT_EQ(relays.close_stopped, 2);
}

// A stop from the open action measures the run from its start, not from the end of the previous run
TEST_F(CurrentBasedCoverRunTest, CommandFromTheOpenActionKeepsThePosition) {
  this->start_(COVER_OPERATION_OPENING);
  this->set_currents_(0.6f, 0.0f);
  this->tick_(1000);
  this->cover_.make_call().set_command_stop().perform();
  const float position = this->cover_.position;
  this->tick_(5000);

  open_stops = &this->cover_;
  this->start_(COVER_OPERATION_OPENING);
  open_stops = nullptr;
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
  EXPECT_NEAR(this->cover_.position, position, 0.001f);
}

// A stop from the stop action also counts as a newer command: the motor must not start again after the pause
TEST_F(CurrentBasedCoverRunTest, StopFromTheStopActionCancelsTheChangeOfDirection) {
  this->start_(COVER_OPERATION_OPENING);
  stop_stops = &this->cover_;
  this->start_(COVER_OPERATION_CLOSING);
  stop_stops = nullptr;
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
  EXPECT_FALSE(this->cancel_start_());
  EXPECT_FALSE(relays.close);
}

// Every start and stop is published when it happens, not with the next update after up to a second
TEST_F(CurrentBasedCoverRunTest, ChangeOfDirectionIsPublishedAtOnce) {
  std::vector<CoverOperation> published;
  this->cover_.add_on_state_callback([this, &published]() { published.push_back(this->cover_.current_operation); });
  this->start_(COVER_OPERATION_OPENING);
  this->start_(COVER_OPERATION_CLOSING);
  run_scheduler(400);
  EXPECT_EQ(published,
            (std::vector<CoverOperation>{COVER_OPERATION_OPENING, COVER_OPERATION_IDLE, COVER_OPERATION_CLOSING}));
}

// A command from the stop action after an obstacle replaces the rollback: it closes fully instead of by 10 %
TEST_F(CurrentBasedCoverRunTest, CommandFromTheStopActionCancelsTheRollback) {
  this->start_(COVER_OPERATION_OPENING);
  stop_closes = &this->cover_;
  this->set_currents_(1.0f, 0.0f);
  this->tick_(1000);
  stop_closes = nullptr;
  this->set_currents_(0.0f, 0.6f);
  run_scheduler(400);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_CLOSING);
  EXPECT_FALSE(this->cancel_start_());
  this->tick_(2000);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_CLOSING);
}

TEST_F(CurrentBasedCoverRunTest, CommandCancelsPendingRollback) {
  this->start_(COVER_OPERATION_OPENING);
  this->set_currents_(1.0f, 0.0f);
  this->tick_(1000);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);

  this->cover_.make_call().set_command_stop().perform();
  this->set_currents_(0.0f, 0.0f);
  run_scheduler(400);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
  EXPECT_FALSE(relays.close);
}

// If the way back is blocked too, rolling back again would reverse the motor without end
TEST_F(CurrentBasedCoverRunTest, RollbackRunsOnlyOnce) {
  this->start_(COVER_OPERATION_OPENING);
  this->set_currents_(1.0f, 0.0f);
  this->tick_(1000);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);

  this->set_currents_(0.0f, 0.0f);
  run_scheduler(400);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_CLOSING);
  EXPECT_TRUE(relays.close);

  this->set_currents_(0.0f, 1.0f);
  this->tick_(600);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
  EXPECT_FALSE(this->cancel_start_());

  // A new command allows a rollback again
  this->start_(COVER_OPERATION_OPENING);
  run_scheduler(400);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_OPENING);
  this->set_currents_(1.0f, 0.0f);
  this->tick_(600);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
  EXPECT_TRUE(this->cancel_start_());
}

// Otherwise a source that keeps sending NaN would reverse a blocked motor without end
TEST_F(CurrentBasedCoverRunTest, PositionThatIsNotANumberAllowsNoSecondRollback) {
  this->start_(COVER_OPERATION_OPENING);
  this->set_currents_(1.0f, 0.0f);
  this->tick_(1000);
  this->set_currents_(0.0f, 0.0f);
  run_scheduler(400);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_CLOSING);

  this->cover_.make_call().set_position(NAN).perform();
  this->set_currents_(0.0f, 1.0f);
  this->tick_(600);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
  EXPECT_FALSE(this->cancel_start_());
}

// As generated for an open action with cover.stop before the step that switches the motor on
static void stop_then_open(const uint8_t &running) {
  open_stops->make_call().set_command_stop().perform();
  if (!running)
    return;
  relays.open = true;
}

TEST_F(CurrentBasedCoverRunTest, StopFromTheOpenActionEndsTheAction) {
  open_stops = &this->cover_;
  this->cover_.set_open_action(TriggerTarget<>(trigger_target_stoppable<stop_then_open>));
  this->start_(COVER_OPERATION_OPENING);
  open_stops = nullptr;
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
  EXPECT_EQ(relays.stops, 1);
  EXPECT_FALSE(relays.open);
}

}  // namespace esphome::current_based::testing
