#include <cmath>

#include "../common.h"

namespace esphome::current_based::testing {

// The checks for one direction of movement, run for opening and closing
class CurrentBasedCoverDirectionTest : public CurrentBasedCoverRunTest,
                                       public ::testing::WithParamInterface<CoverOperation> {
 protected:
  bool opening() const { return GetParam() == COVER_OPERATION_OPENING; }
  CoverOperation reverse() const { return this->opening() ? COVER_OPERATION_CLOSING : COVER_OPERATION_OPENING; }

  // Sets the current of the circuit for this direction and of the other circuit
  void set_motor_currents(float own, float other) {
    this->opening() ? this->set_currents(own, other) : this->set_currents(other, own);
  }

  bool relay_on() const { return this->opening() ? this->relays_.open : this->relays_.close; }
};

TEST_P(CurrentBasedCoverDirectionTest, EndIsReachedWhenTheCurrentDrops) {
  this->start(GetParam());
  this->set_motor_currents(0.6f, 0.0f);
  this->tick(1000);
  EXPECT_EQ(this->cover_.current_operation, GetParam());
  EXPECT_TRUE(this->relay_on());

  this->set_motor_currents(0.0f, 0.0f);
  this->tick(100);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
  EXPECT_EQ(this->cover_.position, this->opening() ? COVER_OPEN : COVER_CLOSED);
  EXPECT_FALSE(this->relay_on());
}

// NaN is not below the moving threshold, so it must not be taken as the end position
TEST_P(CurrentBasedCoverDirectionTest, MissingReadingStopsWithoutReachingTheEnd) {
  this->start(GetParam());
  this->set_motor_currents(0.6f, 0.0f);
  this->tick(1000);

  this->set_motor_currents(NAN, 0.0f);
  this->tick(100);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
  EXPECT_FALSE(this->relay_on());
  EXPECT_NEAR(this->cover_.position, this->opening() ? 0.61f : 0.39f, 0.01f);
}

TEST_P(CurrentBasedCoverDirectionTest, CurrentInTheOtherCircuitIsAMalfunction) {
  this->start(GetParam());
  this->set_motor_currents(0.6f, 0.6f);
  this->tick(1000);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
  EXPECT_EQ(this->relays_.malfunctions, 1);
  EXPECT_NEAR(this->cover_.position, this->opening() ? 0.6f : 0.4f, 0.01f);
}

// During start_sensing_delay the current may still be rising, or the reading may be from before the start
TEST_P(CurrentBasedCoverDirectionTest, CurrentIsNotCheckedDuringStartSensingDelay) {
  this->start(GetParam());
  this->set_motor_currents(1.0f, 0.0f);  // above the obstacle threshold
  this->tick(100);
  EXPECT_EQ(this->cover_.current_operation, GetParam());

  this->set_motor_currents(0.6f, 0.6f);  // current in the other circuit
  this->tick(100);
  EXPECT_EQ(this->cover_.current_operation, GetParam());
  EXPECT_EQ(this->relays_.malfunctions, 0);

  this->tick(400);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
  EXPECT_EQ(this->relays_.malfunctions, 1);
}

TEST_P(CurrentBasedCoverDirectionTest, ObstacleStopsAndSchedulesRollback) {
  this->start(GetParam());
  this->set_motor_currents(1.0f, 0.0f);
  this->tick(1000);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
  EXPECT_FALSE(this->relay_on());
  EXPECT_TRUE(this->cancel_rollback());
}

TEST_P(CurrentBasedCoverDirectionTest, ChangeOfDirectionRunsTheStopActionFirst) {
  this->start(GetParam());
  EXPECT_TRUE(this->relay_on());

  this->start(this->reverse());
  EXPECT_EQ(this->cover_.current_operation, this->reverse());
  EXPECT_EQ(this->relays_.stops, 1);
  EXPECT_FALSE(this->relay_on());
  EXPECT_FALSE(this->relays_.both_on);
}

INSTANTIATE_TEST_SUITE_P(BothDirections, CurrentBasedCoverDirectionTest,
                         ::testing::Values(COVER_OPERATION_OPENING, COVER_OPERATION_CLOSING),
                         [](const ::testing::TestParamInfo<CoverOperation> &info) {
                           return info.param == COVER_OPERATION_OPENING ? "Opening" : "Closing";
                         });

// The stop action of a change of direction may itself send a command; it must not recurse
TEST_F(CurrentBasedCoverRunTest, StopActionMayCommandDuringChangeOfDirection) {
  this->start(COVER_OPERATION_OPENING);
  stop_closes = &this->cover_;

  this->start(COVER_OPERATION_CLOSING);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_CLOSING);
  EXPECT_EQ(this->relays_.stops, 1);
  EXPECT_TRUE(this->relays_.close);
  EXPECT_FALSE(this->relays_.both_on);
}

TEST_F(CurrentBasedCoverRunTest, CommandCancelsPendingRollback) {
  this->start(COVER_OPERATION_OPENING);
  this->set_currents(1.0f, 0.0f);
  this->tick(1000);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);

  this->cover_.make_call().set_command_stop().perform();
  this->set_currents(0.0f, 0.0f);
  this->run_scheduler(400);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
  EXPECT_FALSE(this->relays_.close);
}

// If the way back is blocked too, rolling back again would reverse the motor without end
TEST_F(CurrentBasedCoverRunTest, RollbackRunsOnlyOnce) {
  this->start(COVER_OPERATION_OPENING);
  this->set_currents(1.0f, 0.0f);
  this->tick(1000);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);

  this->set_currents(0.0f, 0.0f);
  this->run_scheduler(400);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_CLOSING);
  EXPECT_TRUE(this->relays_.close);

  this->set_currents(0.0f, 1.0f);
  this->tick(600);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
  EXPECT_FALSE(this->cancel_rollback());

  // A new command allows a rollback again
  this->start(COVER_OPERATION_OPENING);
  this->set_currents(1.0f, 0.0f);
  this->tick(600);
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
  EXPECT_TRUE(this->cancel_rollback());
}

}  // namespace esphome::current_based::testing
