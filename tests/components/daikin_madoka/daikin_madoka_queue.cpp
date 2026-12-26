#include <gtest/gtest.h>

#include <array>

#include "esphome/components/daikin_madoka/daikin_madoka_queue.h"

namespace esphome::daikin_madoka::testing {

static constexpr std::array<uint8_t, 3> POWER_OFF_ARGS{0x20, 1, 0};
static constexpr std::array<uint8_t, 3> POWER_ON_ARGS{0x20, 1, 1};
static constexpr std::array<uint8_t, 3> HEAT_MODE_ARGS{0x20, 1, 4};
static constexpr std::array<uint8_t, 4> HEAT_TARGET_ARGS{0x21, 2, 10, 128};
static constexpr std::array<uint8_t, 4> COOL_TARGET_ARGS{0x20, 2, 12, 0};
static constexpr std::array<uint8_t, 6> FAN_ARGS{0x20, 1, 1, 0x21, 1, 1};

static void enqueue_start(QueryQueue &queue) {
  ASSERT_TRUE(queue.enqueue(CMD_SET_OPERATION_MODE, HEAT_MODE_ARGS, true));
  ASSERT_TRUE(queue.enqueue(CMD_SET_SETPOINT, HEAT_TARGET_ARGS, true));
  ASSERT_TRUE(queue.enqueue(CMD_SET_SETTING_STATUS, POWER_ON_ARGS, true));
}

TEST(DaikinMadokaQueue, RequeuedStartKeepsModeAndBothTargetsAheadOfPower) {
  QueryQueue queue;
  ASSERT_TRUE(queue.enqueue(CMD_SET_SETTING_STATUS, POWER_OFF_ARGS));
  ASSERT_TRUE(queue.enqueue(CMD_SET_SETPOINT, COOL_TARGET_ARGS, true));
  enqueue_start(queue);
  ASSERT_EQ(queue.front().cmd, CMD_SET_OPERATION_MODE);
  queue.pop();
  ASSERT_EQ(queue.front().cmd, CMD_SET_SETPOINT);
  ASSERT_EQ(queue.front().args.size(), 8u);
  EXPECT_EQ(queue.front().args[0], 0x20);
  EXPECT_EQ(queue.front().args[4], 0x21);
  queue.pop();
  ASSERT_EQ(queue.front().cmd, CMD_SET_SETTING_STATUS);
  EXPECT_EQ(queue.front().args[2], 1);
  queue.pop();
  EXPECT_FALSE(queue.has_pending());
}

TEST(DaikinMadokaQueue, LegacyPowerWaitsForModeOnly) {
  QueryQueue queue;
  ASSERT_TRUE(queue.enqueue(CMD_SET_SETTING_STATUS, POWER_OFF_ARGS));
  ASSERT_TRUE(queue.enqueue(CMD_SET_OPERATION_MODE, HEAT_MODE_ARGS));
  ASSERT_TRUE(queue.enqueue(CMD_SET_SETPOINT, HEAT_TARGET_ARGS));
  ASSERT_TRUE(queue.enqueue(CMD_SET_SETTING_STATUS, POWER_ON_ARGS));
  ASSERT_EQ(queue.front().cmd, CMD_SET_OPERATION_MODE);
  queue.pop();
  ASSERT_EQ(queue.front().cmd, CMD_SET_SETTING_STATUS);
  queue.pop();
  ASSERT_EQ(queue.front().cmd, CMD_SET_SETPOINT);
}

TEST(DaikinMadokaQueue, FailedModeOrTargetCancelsDependentWritesButKeepsFan) {
  for (const bool mode_sent : {false, true}) {
    QueryQueue queue;
    enqueue_start(queue);
    ASSERT_TRUE(queue.enqueue(CMD_SET_FAN_SPEED, FAN_ARGS));
    if (mode_sent) {
      queue.pop();
    }
    EXPECT_FALSE(queue.write_failed());
    EXPECT_FALSE(queue.write_failed());
    EXPECT_EQ(queue.front().cmd, mode_sent ? CMD_SET_SETPOINT : CMD_SET_OPERATION_MODE);
    EXPECT_TRUE(queue.write_failed());
    ASSERT_TRUE(queue.has_pending());
    EXPECT_EQ(queue.front().cmd, CMD_SET_FAN_SPEED);
    queue.pop();
    EXPECT_FALSE(queue.has_pending());
  }
}

TEST(DaikinMadokaQueue, RepeatingStartWithoutTargetsKeepsPendingDependencies) {
  for (const bool mode_sent : {false, true}) {
    QueryQueue queue;
    enqueue_start(queue);
    if (mode_sent) {
      queue.pop();
    }
    ASSERT_TRUE(queue.enqueue(CMD_SET_OPERATION_MODE, HEAT_MODE_ARGS));
    ASSERT_TRUE(queue.enqueue(CMD_SET_SETTING_STATUS, POWER_ON_ARGS));
    ASSERT_EQ(queue.front().cmd, CMD_SET_OPERATION_MODE);
    EXPECT_TRUE(queue.front().requires_profile);
    queue.pop();
    ASSERT_EQ(queue.front().cmd, CMD_SET_SETPOINT);
    EXPECT_FALSE(queue.write_failed());
    EXPECT_FALSE(queue.write_failed());
    EXPECT_TRUE(queue.write_failed());
    EXPECT_FALSE(queue.has_pending());
  }
}

TEST(DaikinMadokaQueue, NewEditAfterTargetWasSentPrecedesPendingPowerOn) {
  for (const bool target_fails : {false, true}) {
    QueryQueue queue;
    enqueue_start(queue);
    queue.pop();  // Mode sent.
    queue.pop();  // First target sent, power-on still waiting.
    ASSERT_TRUE(queue.enqueue(CMD_SET_SETPOINT, COOL_TARGET_ARGS, true));
    ASSERT_EQ(queue.front().cmd, CMD_SET_SETPOINT);
    EXPECT_EQ(queue.front().args[0], 0x20);
    if (target_fails) {
      EXPECT_FALSE(queue.write_failed());
      EXPECT_FALSE(queue.write_failed());
      EXPECT_TRUE(queue.write_failed());
    } else {
      queue.pop();
      ASSERT_TRUE(queue.has_pending());
      ASSERT_EQ(queue.front().cmd, CMD_SET_SETTING_STATUS);
      EXPECT_EQ(queue.front().args[2], 1);
      queue.pop();
    }
    EXPECT_FALSE(queue.has_pending());
  }
}

TEST(DaikinMadokaQueue, NewTargetLinksModeOnlyStartButNeverDelaysOff) {
  QueryQueue queue;
  ASSERT_TRUE(queue.enqueue(CMD_SET_OPERATION_MODE, HEAT_MODE_ARGS));
  ASSERT_TRUE(queue.enqueue(CMD_SET_SETTING_STATUS, POWER_ON_ARGS));
  ASSERT_TRUE(queue.enqueue(CMD_SET_SETPOINT, HEAT_TARGET_ARGS, true));
  EXPECT_TRUE(queue.cancel_profile());
  EXPECT_FALSE(queue.has_pending());
  ASSERT_TRUE(queue.enqueue(CMD_SET_SETTING_STATUS, POWER_OFF_ARGS));
  ASSERT_TRUE(queue.enqueue(CMD_SET_SETPOINT, COOL_TARGET_ARGS, true));
  ASSERT_EQ(queue.front().cmd, CMD_SET_SETTING_STATUS);
  EXPECT_EQ(queue.front().args[2], 0);
  EXPECT_FALSE(queue.front().requires_profile);
}

TEST(DaikinMadokaQueue, ReplacingPowerOnWithOffSurvivesFailedTargetAndRetries) {
  QueryQueue queue;
  enqueue_start(queue);
  queue.pop();
  ASSERT_TRUE(queue.enqueue(CMD_SET_SETTING_STATUS, POWER_OFF_ARGS));
  EXPECT_FALSE(queue.write_failed());
  EXPECT_FALSE(queue.write_failed());
  EXPECT_TRUE(queue.write_failed());
  ASSERT_TRUE(queue.has_pending());
  ASSERT_EQ(queue.front().cmd, CMD_SET_SETTING_STATUS);
  EXPECT_EQ(queue.front().args[2], 0);
  for (int i = 0; i < 5; i++) {
    EXPECT_FALSE(queue.write_failed());
  }
  EXPECT_TRUE(queue.has_pending());
}

TEST(DaikinMadokaQueue, ProfileCancellationOnlyReportsNewlyCancelledCommands) {
  QueryQueue queue;
  enqueue_start(queue);
  ASSERT_TRUE(queue.enqueue(CMD_SET_SETTING_STATUS, POWER_OFF_ARGS));
  ASSERT_TRUE(queue.enqueue(CMD_SET_FAN_SPEED, FAN_ARGS));
  EXPECT_TRUE(queue.cancel_profile());
  EXPECT_FALSE(queue.cancel_profile());
  ASSERT_TRUE(queue.has_pending());
  ASSERT_EQ(queue.front().cmd, CMD_SET_SETTING_STATUS);
  EXPECT_EQ(queue.front().args[2], 0);
  queue.pop();
  ASSERT_TRUE(queue.has_pending());
  EXPECT_EQ(queue.front().cmd, CMD_SET_FAN_SPEED);
  queue.pop();
  EXPECT_FALSE(queue.has_pending());
}

TEST(DaikinMadokaQueue, ReplacingAnEditResetsItsRetryCount) {
  QueryQueue queue;
  ASSERT_TRUE(queue.enqueue(CMD_SET_SETPOINT, HEAT_TARGET_ARGS, true));
  EXPECT_FALSE(queue.write_failed());
  EXPECT_FALSE(queue.write_failed());
  ASSERT_TRUE(queue.enqueue(CMD_SET_SETPOINT, COOL_TARGET_ARGS, true));
  EXPECT_FALSE(queue.write_failed());
  EXPECT_FALSE(queue.write_failed());
  EXPECT_TRUE(queue.write_failed());
  EXPECT_FALSE(queue.has_pending());
}

}  // namespace esphome::daikin_madoka::testing
