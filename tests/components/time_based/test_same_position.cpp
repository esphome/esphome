#include <gtest/gtest.h>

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

struct Move {
  float from;
  float target;
};

class TimeBasedCoverMoveTest : public ::testing::TestWithParam<Move> {
 protected:
  void SetUp() override {
    this->cover_.set_open_duration(10000);
    this->cover_.set_close_duration(10000);
    this->cover_.position = GetParam().from;
  }

  void run_until_idle_() {
    for (int i = 0; i < 1000 && this->cover_.current_operation != COVER_OPERATION_IDLE; i++) {
      delay(LOOP_MS);
      this->cover_.loop();
    }
  }

  TimeBasedCover cover_;
};

TEST_P(TimeBasedCoverMoveTest, EndsAtTheTargetAndStaysWhenSentThereAgain) {
  this->cover_.make_call().set_position(GetParam().target).perform();
  this->run_until_idle_();
  ASSERT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
  EXPECT_EQ(this->cover_.position, GetParam().target);

  this->cover_.make_call().set_position(GetParam().target).perform();
  EXPECT_EQ(this->cover_.current_operation, COVER_OPERATION_IDLE);
}

INSTANTIATE_TEST_SUITE_P(Moves, TimeBasedCoverMoveTest,
                         ::testing::Values(Move{0.10f, 0.40f}, Move{0.90f, 0.40f}, Move{0.40f, 0.41f},
                                           Move{0.41f, 0.40f}, Move{0.50f, COVER_OPEN}, Move{0.50f, COVER_CLOSED}));

TEST(TimeBasedCoverTest, MovingCoverTakesTheNewTarget) {
  TimeBasedCover cover;
  cover.set_open_duration(10000);
  cover.set_close_duration(10000);
  cover.position = 0.402f;
  cover.make_call().set_command_open().perform();
  ASSERT_EQ(cover.current_operation, COVER_OPERATION_OPENING);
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
  cover::CoverOperation expected_operation;
  float expected_position;
};

// A move from 0.10 ends at 0.40, and its stop action sends the cover on to next_target
class TimeBasedCoverChainedMoveTest : public ::testing::TestWithParam<ChainedMove> {};

TEST_P(TimeBasedCoverChainedMoveTest, MoveStartedByTheStopActionStartsFromTheReachedPositionAndEndsAtItsTarget) {
  TimeBasedCover cover;
  chained_cover = &cover;
  chained_target = GetParam().next_target;
  cover.set_open_duration(10000);
  cover.set_close_duration(10000);
  cover.set_manual_control(GetParam().manual_control);
  cover.position = 0.10f;
  cover.make_call().set_position(0.40f).perform();
  cover.set_stop_action(TriggerTarget<>(move_on));
  for (int i = 0; i < 1000 && cover.current_operation == COVER_OPERATION_OPENING && cover.position < 0.40f; i++) {
    delay(LOOP_MS);
    cover.loop();
  }
  EXPECT_EQ(cover.current_operation, GetParam().expected_operation);
  EXPECT_EQ(cover.position, GetParam().expected_position);

  cover.set_stop_action(TriggerTarget<>());
  for (int i = 0; i < 1000 && cover.current_operation != COVER_OPERATION_IDLE; i++) {
    delay(LOOP_MS);
    cover.loop();
  }
  EXPECT_EQ(cover.current_operation, COVER_OPERATION_IDLE);
  EXPECT_EQ(cover.position, GetParam().next_target);
  chained_cover = nullptr;
}

INSTANTIATE_TEST_SUITE_P(Chains, TimeBasedCoverChainedMoveTest,
                         ::testing::Values(
                             // On to another position
                             ChainedMove{0.20f, false, COVER_OPERATION_CLOSING, 0.40f},
                             // Just past the target, inside the overshoot of the last loop (0.4008)
                             ChainedMove{0.4004f, false, COVER_OPERATION_OPENING, 0.40f},
                             // Manual control assumes the cover is at the other end when sent to an end
                             ChainedMove{COVER_CLOSED, true, COVER_OPERATION_CLOSING, COVER_OPEN}));

}  // namespace esphome::time_based::testing
