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

// A stop action that sends the cover straight on to another position
void close_to_a_fifth(TriggerTargetOp op) {
  if (op != TriggerTargetOp::TRIGGER_TARGET_OP_STOP)
    chained_cover->make_call().set_position(0.20f).perform();
}

}  // namespace

TEST(TimeBasedCoverTest, MoveStartedByTheStopActionRunsToItsTarget) {
  TimeBasedCover cover;
  chained_cover = &cover;
  cover.set_open_duration(10000);
  cover.set_close_duration(10000);
  cover.position = 0.10f;
  cover.make_call().set_position(0.40f).perform();
  cover.set_stop_action(TriggerTarget<>(close_to_a_fifth));
  for (int i = 0; i < 1000 && cover.current_operation == COVER_OPERATION_OPENING; i++) {
    delay(LOOP_MS);
    cover.loop();
  }
  ASSERT_EQ(cover.current_operation, COVER_OPERATION_CLOSING);
  EXPECT_EQ(cover.position, 0.40f);

  cover.set_stop_action(TriggerTarget<>());
  delay(LOOP_MS);
  cover.loop();
  EXPECT_EQ(cover.current_operation, COVER_OPERATION_CLOSING);
  chained_cover = nullptr;
}

}  // namespace esphome::time_based::testing
