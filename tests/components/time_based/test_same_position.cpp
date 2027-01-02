#include <gtest/gtest.h>

#include <cmath>

#include "esphome/components/time_based/cover/time_based_cover.h"
#include "esphome/core/hal.h"

namespace esphome::time_based::testing {

using cover::COVER_CLOSED;
using cover::COVER_OPEN;
using cover::COVER_OPERATION_CLOSING;
using cover::COVER_OPERATION_IDLE;
using cover::COVER_OPERATION_OPENING;

// The main loop runs about every 16 ms, so a movement stops up to one loop past its target
static constexpr uint32_t LOOP_MS = 16;
static constexpr uint32_t DURATION_MS = 10000;
static constexpr float ONE_LOOP = static_cast<float>(LOOP_MS) / DURATION_MS;

class TimeBasedCoverTestBase {
 protected:
  void set_up_(float position) {
    this->cover_.set_open_duration(DURATION_MS);
    this->cover_.set_close_duration(DURATION_MS);
    this->cover_.position = position;
    this->cover_.setup();
    this->cover_.position = position;
  }

  void run_until_idle_() {
    for (int i = 0; i < 1000 && this->cover_.current_operation != COVER_OPERATION_IDLE; i++) {
      delay(LOOP_MS);
      this->cover_.loop();
    }
  }

  void move_to_(float target) {
    this->cover_.make_call().set_position(target).perform();
    this->run_until_idle_();
  }

  TimeBasedCover cover_;
};

struct Move {
  float from;
  float target;
};

class TimeBasedCoverMoveTest : public TimeBasedCoverTestBase, public ::testing::TestWithParam<Move> {
 protected:
  void SetUp() override { this->set_up_(GetParam().from); }
};

TEST_P(TimeBasedCoverMoveTest, StaysWhenSentToTheTargetItJustReached) {
  this->move_to_(GetParam().target);
  ASSERT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
  EXPECT_LE(std::abs(this->cover_.position - GetParam().target), ONE_LOOP);

  this->cover_.make_call().set_position(GetParam().target).perform();
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
}

namespace {

// The motor: how far it really moved, from the time each action ran
struct Motor {
  int direction{0};
  uint32_t since{0};
  float position{0.0f};
  void run(int new_direction) {
    const uint32_t now = millis();
    this->position += this->direction * static_cast<float>(now - this->since) / DURATION_MS;
    this->direction = new_direction;
    this->since = now;
  }
};
Motor motor;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

void motor_open(TriggerTargetOp op) {
  if (op != TriggerTargetOp::TRIGGER_TARGET_OP_STOP)
    motor.run(1);
}
void motor_close(TriggerTargetOp op) {
  if (op != TriggerTargetOp::TRIGGER_TARGET_OP_STOP)
    motor.run(-1);
}
void motor_stop(TriggerTargetOp op) {
  if (op != TriggerTargetOp::TRIGGER_TARGET_OP_STOP)
    motor.run(0);
}

}  // namespace

TEST_P(TimeBasedCoverMoveTest, ManyStepsKeepThePositionAccurate) {
  // The position keeps the time the cover really moved, so repeated steps do not add up an error
  motor = Motor{0, millis(), GetParam().from};
  this->cover_.set_open_action(TriggerTarget<>(motor_open));
  this->cover_.set_close_action(TriggerTarget<>(motor_close));
  this->cover_.set_stop_action(TriggerTarget<>(motor_stop));
  this->move_to_(GetParam().target);
  const float step = GetParam().target > GetParam().from ? 0.01f : -0.01f;
  float target = GetParam().target;
  for (int i = 0; i < 20; i++) {
    target += step;
    this->move_to_(target);
  }
  EXPECT_LE(std::abs(this->cover_.position - target), ONE_LOOP);
  EXPECT_LE(std::abs(this->cover_.position - motor.position), ONE_LOOP / 4);
}

INSTANTIATE_TEST_SUITE_P(Moves, TimeBasedCoverMoveTest,
                         ::testing::Values(Move{0.10f, 0.40f}, Move{0.90f, 0.60f}, Move{0.40f, 0.41f},
                                           Move{0.61f, 0.60f}));

class TimeBasedCoverPositionTest : public TimeBasedCoverTestBase, public ::testing::Test {
 protected:
  void SetUp() override { this->set_up_(0.10f); }
};

TEST_F(TimeBasedCoverPositionTest, SmallStepPastTheReachedTargetStillMoves) {
  this->move_to_(0.40f);
  this->cover_.make_call().set_position(0.40f + ONE_LOOP * 2).perform();
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_OPENING);
}

TEST_F(TimeBasedCoverPositionTest, PositionSetFromOutsideStillMoves) {
  this->move_to_(0.40f);
  this->cover_.position = COVER_CLOSED;  // a lambda or cover.template.publish, for example at a limit switch
  this->cover_.make_call().set_position(0.40f).perform();
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_OPENING);
}

TEST_F(TimeBasedCoverPositionTest, AlwaysMovesToTheEnds) {
  this->move_to_(COVER_OPEN);
  EXPECT_EQ(this->cover_.position, COVER_OPEN);
  this->move_to_(COVER_CLOSED);
  EXPECT_EQ(this->cover_.position, COVER_CLOSED);
}

TEST_F(TimeBasedCoverPositionTest, StoppedMoveStillGoesToItsTargetLater) {
  this->cover_.make_call().set_position(0.40f).perform();
  for (int i = 0; i < 20; i++) {
    delay(LOOP_MS);
    this->cover_.loop();
  }
  this->cover_.make_call().set_command_stop().perform();
  ASSERT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
  this->cover_.make_call().set_position(0.40f).perform();
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_OPENING);
}

TEST_F(TimeBasedCoverPositionTest, ToggledMoveStillGoesToItsTargetLater) {
  this->cover_.make_call().set_position(0.40f).perform();
  for (int i = 0; i < 20; i++) {
    delay(LOOP_MS);
    this->cover_.loop();
  }
  this->cover_.make_call().set_command_toggle().perform();
  ASSERT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
  this->cover_.make_call().set_position(0.40f).perform();
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_OPENING);
}

TEST_F(TimeBasedCoverPositionTest, MovingCoverTakesTheNewTarget) {
  this->cover_.position = 0.402f;
  this->cover_.make_call().set_command_open().perform();
  ASSERT_EQ(this->cover_.current_operation, COVER_OPERATION_OPENING);
  this->cover_.make_call().set_position(0.40f).perform();
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_CLOSING);
}

TEST(TimeBasedCoverBootTest, RequestForTheRestoredPositionDoesNotMove) {
  TimeBasedCover cover;
  cover.set_open_duration(DURATION_MS);
  cover.set_close_duration(DURATION_MS);
  cover.setup();
  cover.make_call().set_position(cover.position).perform();
  EXPECT_EQ(cover.current_operation, COVER_OPERATION_IDLE);
  cover.make_call().set_position(0.40f).perform();
  EXPECT_EQ(cover.current_operation, COVER_OPERATION_CLOSING);
}

namespace {

TimeBasedCover *chained_cover = nullptr;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
float chained_target = 0.0f;              // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

// A stop action that sends the cover straight on to another position
void move_on(TriggerTargetOp op) {
  if (op != TriggerTargetOp::TRIGGER_TARGET_OP_STOP)
    chained_cover->make_call().set_position(chained_target).perform();
}

}  // namespace

struct ChainedMove {
  float next_target;
  bool manual_control;
};

// A move from 0.10 ends at 0.40, and its stop action sends the cover on to next_target
class TimeBasedCoverChainedMoveTest : public ::testing::TestWithParam<ChainedMove> {};

TEST_P(TimeBasedCoverChainedMoveTest, MoveStartedByTheStopActionRunsToItsTarget) {
  TimeBasedCover cover;
  chained_cover = &cover;
  chained_target = GetParam().next_target;
  cover.set_open_duration(DURATION_MS);
  cover.set_close_duration(DURATION_MS);
  cover.set_manual_control(GetParam().manual_control);
  cover.position = 0.10f;
  cover.make_call().set_position(0.40f).perform();
  cover.set_stop_action(TriggerTarget<>(move_on));
  for (int i = 0; i < 1000 && cover.current_operation == COVER_OPERATION_OPENING; i++) {
    delay(LOOP_MS);
    cover.loop();
  }
  EXPECT_NE(cover.current_operation, COVER_OPERATION_IDLE);

  cover.set_stop_action(TriggerTarget<>());
  for (int i = 0; i < 1000 && cover.current_operation != COVER_OPERATION_IDLE; i++) {
    delay(LOOP_MS);
    cover.loop();
  }
  EXPECT_LE(std::abs(cover.position - GetParam().next_target), ONE_LOOP);
  chained_cover = nullptr;
}

INSTANTIATE_TEST_SUITE_P(Chains, TimeBasedCoverChainedMoveTest,
                         ::testing::Values(ChainedMove{0.20f, false},
                                           // Manual control assumes the cover is at the other end when sent to one
                                           ChainedMove{COVER_CLOSED, true}));

}  // namespace esphome::time_based::testing
