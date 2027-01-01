// Tests for CurrentBasedActuator: position by run time, end positions and obstacles by current, max_duration,
// change of direction, missing and stale readings.
#include <cmath>
#include <cstdint>

#include <gtest/gtest.h>

#include "esphome/components/current_based/valve/current_based_actuator.h"

namespace esphome::current_based::testing {

namespace {

constexpr float MOVING = 0.05f;        // current of a motor running open is above this
constexpr float CLOSE_MOVING = 0.15f;  // the same for close
constexpr float OBSTACLE = 0.30f;      // A above this means blocked
constexpr float RUN = 0.20f;           // current of a running motor
constexpr float BLOCK = 0.50f;         // current of a blocked motor
constexpr float OFF = 0.0f;            // current after the end switch cut the motor

CurrentBasedActuator make() {
  CurrentBasedActuator a;
  a.config.open_duration = 10000;
  a.config.close_duration = 20000;
  a.config.open_moving_current_threshold = MOVING;
  a.config.close_moving_current_threshold = CLOSE_MOVING;
  a.config.open_obstacle_current_threshold = OBSTACLE;
  a.config.close_obstacle_current_threshold = OBSTACLE;
  a.config.start_sensing_delay = 500;
  a.config.obstacle_rollback = 0.1f;
  a.config.direction_change_wait_time = 300;
  return a;
}

/// One loop() with both readings taken just now.
Step loop_at(CurrentBasedActuator &a, uint32_t now, float open_current, float close_current) {
  return a.loop(now, Reading{open_current, now}, Reading{close_current, now});
}

/// Runs loop() every 10 ms with fixed readings (value and time); returns the first step with an event, or the last.
Step run_with(CurrentBasedActuator &a, uint32_t &now, uint32_t duration, Reading open, Reading close) {
  Step step{a.motion()};
  const uint32_t end = now + duration;
  while (now != end) {
    now += 10;
    step = a.loop(now, open, close);
    if (step.event != Event::EVENT_NONE)
      break;
  }
  return step;
}

/// Runs loop() every 10 ms for `duration`, starting at `now`, with fixed currents; returns the first step that stopped
/// the motor (event != NONE), or the last step. `now` is advanced to the time of that step.
Step run(CurrentBasedActuator &a, uint32_t &now, uint32_t duration, float open_current, float close_current) {
  Step step{a.motion()};
  const uint32_t end = now + duration;
  while (now != end) {
    now += 10;
    step = loop_at(a, now, open_current, close_current);
    if (step.event != Event::EVENT_NONE)
      break;
  }
  return step;
}

}  // namespace

TEST(CurrentBasedActuatorTest, PositionFollowsRunTime) {
  auto a = make();
  a.set_position(0.0f);
  uint32_t now = 1000;
  Step s = a.move_to(now, 0.5f);
  EXPECT_TRUE(s.from == Motion::MOTION_STOP);
  EXPECT_TRUE(a.motion() == Motion::MOTION_OPEN);
  // As the cover: first publish after 1 s, so on_open/on_closed do not repeat.
  EXPECT_TRUE(s.publish == Publish::PUBLISH_NONE);
  s = run(a, now, 2500, RUN, OFF);
  EXPECT_TRUE(s.event == Event::EVENT_NONE);
  EXPECT_NEAR(a.position(), 0.25, 1e-4);
  s = run(a, now, 5000, RUN, OFF);
  EXPECT_TRUE(s.event == Event::EVENT_TARGET_REACHED);
  EXPECT_TRUE(s.publish == Publish::PUBLISH_STATE);
  EXPECT_TRUE(a.motion() == Motion::MOTION_STOP);
  EXPECT_NEAR(a.position(), 0.5, 1e-3);
  // Closing uses close_duration (20 s): 0.5 -> 0.25 takes 5 s.
  a.move_to(now += 300, 0.25f);
  EXPECT_TRUE(a.motion() == Motion::MOTION_CLOSE);
  uint32_t start = now;
  s = run(a, now, 10000, OFF, RUN);
  EXPECT_TRUE(s.event == Event::EVENT_TARGET_REACHED);
  EXPECT_NEAR(now - start, 5000, 50);  // two runs of 10 ms steps
  EXPECT_NEAR(a.position(), 0.25, 1e-3);
}

TEST(CurrentBasedActuatorTest, EndPositionByCurrent) {
  auto a = make();
  a.set_position(0.2f);
  uint32_t now = 0;
  a.move_to(now, 1.0f);
  // Run time alone does not end the run at an end position: 12 s exceed the 8 s still to go.
  Step s = run(a, now, 12000, RUN, OFF);
  EXPECT_TRUE(s.event == Event::EVENT_NONE);
  EXPECT_TRUE(a.motion() == Motion::MOTION_OPEN);
  EXPECT_NEAR(a.position(), 0.99, 1e-6);  // not reported as open before the current confirms it
  s = run(a, now, 100, OFF, OFF);
  EXPECT_TRUE(s.event == Event::EVENT_END_REACHED);
  EXPECT_TRUE(s.publish == Publish::PUBLISH_STATE);
  EXPECT_NEAR(s.run_ms, 12010, 1);
  EXPECT_TRUE(a.motion() == Motion::MOTION_STOP);
  EXPECT_EQ(a.position(), 1.0f);
  // Confirmed: the same command starts no run.
  a.move_to(now, 1.0f);
  EXPECT_TRUE(a.motion() == Motion::MOTION_STOP);
}

TEST(CurrentBasedActuatorTest, EndSwitchCorrectsDrift) {
  // Estimated position 0.5, but the valve was really almost closed: the current decides.
  auto a = make();
  a.set_position(0.5f);
  uint32_t now = 0;
  a.move_to(now, 0.0f);
  Step s = run(a, now, 1000, OFF, RUN);
  EXPECT_TRUE(s.event == Event::EVENT_NONE);
  s = run(a, now, 100, OFF, OFF);
  EXPECT_TRUE(s.event == Event::EVENT_END_REACHED);
  EXPECT_EQ(a.position(), 0.0f);
}

TEST(CurrentBasedActuatorTest, CurrentIgnoredDuringStartSensingDelay) {
  auto a = make();
  a.set_position(0.5f);
  uint32_t now = 0;
  a.move_to(now, 1.0f);
  // Stale idle reading (0 A), inrush above the obstacle threshold and current in the other circuit: all ignored.
  Step s = run(a, now, 500, OFF, OFF);
  EXPECT_TRUE(s.event == Event::EVENT_NONE);
  s = loop_at(a, now, BLOCK, RUN);
  EXPECT_TRUE(s.event == Event::EVENT_NONE);
  EXPECT_TRUE(a.motion() == Motion::MOTION_OPEN);
  s = loop_at(a, now + 10, OFF, OFF);
  EXPECT_TRUE(s.event == Event::EVENT_END_REACHED);
}

TEST(CurrentBasedActuatorTest, ObstacleStopsAndRollsBack) {
  auto a = make();
  a.set_position(0.5f);
  uint32_t now = 0;
  a.move_to(now, 1.0f);
  Step s = run(a, now, 2000, RUN, OFF);
  EXPECT_TRUE(s.event == Event::EVENT_NONE);
  s = loop_at(a, now += 10, BLOCK, OFF);
  EXPECT_TRUE(s.event == Event::EVENT_BLOCKED);
  EXPECT_TRUE(a.motion() == Motion::MOTION_STOP);
  float blocked_at = a.position();
  EXPECT_NEAR(blocked_at, 0.701, 1e-3);
  EXPECT_TRUE(a.is_waiting());
  EXPECT_TRUE(a.is_rollback());
  EXPECT_EQ(a.wait_left(now + 100), 200u);
  s = a.start_waiting(now += 300);
  EXPECT_TRUE(s.from == Motion::MOTION_STOP);
  EXPECT_FALSE(a.is_waiting());
  EXPECT_TRUE(a.motion() == Motion::MOTION_CLOSE);
  EXPECT_NEAR(a.target(), blocked_at - 0.1, 1e-6);
  s = run(a, now, 5000, OFF, RUN);
  EXPECT_TRUE(s.event == Event::EVENT_TARGET_REACHED);
  EXPECT_NEAR(a.position(), blocked_at - 0.1, 1e-3);
}

TEST(CurrentBasedActuatorTest, ObstacleWhileClosingRollsBackOpen) {
  auto a = make();
  a.set_position(0.5f);
  uint32_t now = 0;
  a.move_to(now, 0.0f);
  run(a, now, 1000, OFF, RUN);
  Step s = loop_at(a, now += 10, OFF, BLOCK);
  EXPECT_TRUE(s.event == Event::EVENT_BLOCKED);
  a.start_waiting(now + 300);
  EXPECT_TRUE(a.motion() == Motion::MOTION_OPEN);
  EXPECT_NEAR(a.target(), a.position() + 0.1, 1e-6);
}

// The estimate stops at 1 %, so a rollback to a position between that and the end stops there
TEST(CurrentBasedActuatorTest, RollbackNextToAnEndStopsBeforeIt) {
  auto a = make();
  a.set_position(0.055f);
  uint32_t now = 0;
  a.move_to(now, 1.0f);
  Step s = run(a, now, 1000, BLOCK, OFF);
  ASSERT_TRUE(s.event == Event::EVENT_BLOCKED);
  ASSERT_NEAR(a.position(), 0.106f, 0.001f);
  a.start_waiting(now += 300);
  s = run(a, now, 5000, OFF, RUN);
  EXPECT_TRUE(s.event == Event::EVENT_TARGET_REACHED);
  EXPECT_NEAR(a.position(), 0.01f, 0.001f);
}

TEST(CurrentBasedActuatorTest, RollbackOnlyOnce) {
  // Seized valve: blocked in both directions. One rollback, then it stays put.
  auto a = make();
  a.set_position(0.5f);
  uint32_t now = 0;
  a.move_to(now, 1.0f);
  run(a, now, 1000, RUN, OFF);
  Step s = loop_at(a, now += 10, BLOCK, OFF);
  EXPECT_TRUE(s.event == Event::EVENT_BLOCKED);
  ASSERT_TRUE(a.is_waiting());
  a.start_waiting(now += 300);
  EXPECT_TRUE(a.motion() == Motion::MOTION_CLOSE);
  run(a, now, 1000, OFF, RUN);
  s = loop_at(a, now += 10, OFF, BLOCK);
  EXPECT_TRUE(s.event == Event::EVENT_BLOCKED);
  EXPECT_FALSE(a.is_waiting());
  // A new command allows a rollback again.
  a.move_to(now += 300, 1.0f);
  run(a, now, 1000, RUN, OFF);
  loop_at(a, now + 10, BLOCK, OFF);
  EXPECT_TRUE(a.is_waiting());
}

// Stop and toggle clear the mark of the rollback, so an obstacle in the run after them is rolled back again
TEST(CurrentBasedActuatorTest, StopAndToggleAllowARollbackAgain) {
  for (const bool with_toggle : {false, true}) {
    auto a = make();
    a.set_position(0.5f);
    uint32_t now = 0;
    a.move_to(now, 1.0f);
    loop_at(a, now += 1000, BLOCK, OFF);
    a.start_waiting(now += 300);
    loop_at(a, now += 510, OFF, BLOCK);
    EXPECT_TRUE(a.is_rollback());
    if (with_toggle) {
      a.toggle(now + 1000);
    } else {
      a.stop(now + 1000);
    }
    EXPECT_FALSE(a.is_rollback());
  }
}

TEST(CurrentBasedActuatorTest, NoObstacleThresholdMeansNoObstacleDetection) {
  CurrentBasedActuator a;  // make() sets the thresholds
  a.config.open_duration = 10000;
  a.config.open_moving_current_threshold = MOVING;
  uint32_t now = 0;
  a.move_to(now, 1.0f);
  EXPECT_TRUE(run(a, now, 2000, 100.0f, OFF).event == Event::EVENT_NONE);
}

TEST(CurrentBasedActuatorTest, MalfunctionWhenCurrentInOtherCircuit) {
  auto a = make();
  a.set_position(0.5f);
  uint32_t now = 0;
  a.move_to(now, 1.0f);
  run(a, now, 1000, RUN, OFF);
  Step s = loop_at(a, now + 10, RUN, RUN);
  EXPECT_TRUE(s.event == Event::EVENT_MALFUNCTION);
  EXPECT_TRUE(a.motion() == Motion::MOTION_STOP);
  EXPECT_TRUE(a.position() < 1.0f);  // never treated as an end position
}

TEST(CurrentBasedActuatorTest, MaxDurationStops) {
  auto a = make();
  a.config.max_duration = 15000;
  a.set_position(0.0f);
  uint32_t now = 0;
  a.move_to(now, 1.0f);
  // No end switch: the current never falls.
  Step s = run(a, now, 20000, RUN, OFF);
  // The run time (10 s) is used up: the end counts as reached, with a warning that the current did not show it.
  EXPECT_TRUE(s.event == Event::EVENT_END_NOT_DETECTED);
  EXPECT_NEAR(now, 15010, 1);
  EXPECT_TRUE(a.motion() == Motion::MOTION_STOP);
  EXPECT_EQ(a.position(), 1.0f);
  // A controller repeating "open" does not run the motor for max_duration again.
  s = a.move_to(now, 1.0f);
  EXPECT_TRUE(a.motion() == Motion::MOTION_STOP);
  EXPECT_TRUE(s.publish == Publish::PUBLISH_NONE);
}

TEST(CurrentBasedActuatorTest, MaxDurationBeforeTheRunTimeIsUsedUp) {
  // max_duration shorter than the way still to go (e.g. a slow, stiff valve): plain stop, position stays an estimate.
  auto a = make();
  a.config.max_duration = 4000;
  a.set_position(0.0f);
  uint32_t now = 0;
  a.move_to(now, 1.0f);
  Step s = run(a, now, 6000, RUN, OFF);
  EXPECT_TRUE(s.event == Event::EVENT_MAX_DURATION);
  EXPECT_NEAR(a.position(), 0.4, 2e-3);
  a.move_to(now, 1.0f);
  EXPECT_TRUE(a.motion() == Motion::MOTION_OPEN);
}

TEST(CurrentBasedActuatorTest, MaxDurationAfterABlockedLoop) {
  // The loop is blocked from before the target until after max_duration, so the motor ran past the target.
  auto a = make();
  a.config.max_duration = 10500;
  a.config.sensor_timeout = 5000;
  a.set_position(0.0f);
  a.move_to(0, 0.9f);
  EXPECT_TRUE(loop_at(a, 8900, RUN, OFF).event == Event::EVENT_NONE);
  Step s = a.loop(10550, Reading{RUN, 8900}, Reading{OFF, 8900});
  EXPECT_TRUE(s.event == Event::EVENT_MAX_DURATION);
  EXPECT_TRUE(a.motion() == Motion::MOTION_STOP);
}

TEST(CurrentBasedActuatorTest, MaxDurationCountsFromLastChangeOfDirection) {
  auto a = make();
  a.config.max_duration = 3000;
  a.set_position(0.5f);
  uint32_t now = 0;
  a.move_to(now, 1.0f);
  run(a, now, 2000, RUN, OFF);
  a.move_to(now, 0.0f);
  a.start_waiting(now += 300);
  EXPECT_TRUE(a.motion() == Motion::MOTION_CLOSE);
  Step s = run(a, now, 2500, OFF, RUN);
  EXPECT_TRUE(s.event == Event::EVENT_NONE);
  s = run(a, now, 1000, OFF, RUN);
  EXPECT_TRUE(s.event == Event::EVENT_MAX_DURATION);
}

TEST(CurrentBasedActuatorTest, NanReadingStopsWithoutEndPosition) {
  auto a = make();
  a.set_position(0.5f);
  uint32_t now = 0;
  a.move_to(now, 1.0f);
  // NaN during the start sensing delay is not judged yet.
  Step s = run(a, now, 500, NAN, OFF);
  EXPECT_TRUE(s.event == Event::EVENT_NONE);
  s = loop_at(a, now += 10, NAN, OFF);
  EXPECT_TRUE(s.event == Event::EVENT_NAN_READING);
  EXPECT_TRUE(s.publish == Publish::PUBLISH_STATE);
  EXPECT_TRUE(a.motion() == Motion::MOTION_STOP);
  EXPECT_NEAR(a.position(), 0.551, 1e-3);  // run-time estimate, not the end position

  // NaN in the other circuit is no malfunction; the run goes on.
  a.move_to(now += 300, 0.0f);
  s = run(a, now, 1000, NAN, RUN);
  EXPECT_TRUE(s.event == Event::EVENT_NONE);
  EXPECT_TRUE(a.motion() == Motion::MOTION_CLOSE);
}

TEST(CurrentBasedActuatorTest, ChangeOfDirection) {
  auto a = make();
  a.set_position(0.5f);
  uint32_t now = 0;
  a.move_to(now, 1.0f);
  run(a, now, 2000, RUN, OFF);
  // Stops first and waits
  Step s = a.move_to(now, 0.3f);
  EXPECT_TRUE(s.from == Motion::MOTION_OPEN);
  EXPECT_TRUE(s.publish == Publish::PUBLISH_STATE);
  EXPECT_TRUE(a.motion() == Motion::MOTION_STOP);
  EXPECT_TRUE(a.is_waiting());
  EXPECT_FALSE(a.is_rollback());
  EXPECT_NEAR(a.position(), 0.7, 1e-3);
  EXPECT_EQ(a.wait_left(now), 300u);
  s = a.start_waiting(now += 300);
  EXPECT_TRUE(s.from == Motion::MOTION_STOP);
  EXPECT_TRUE(a.motion() == Motion::MOTION_CLOSE);
  // A new target in the same direction keeps the run going.
  s = a.move_to(now + 10, 0.2f);
  EXPECT_TRUE(s.from == Motion::MOTION_CLOSE);
  EXPECT_TRUE(a.motion() == Motion::MOTION_CLOSE);
  EXPECT_NEAR(a.target(), 0.2, 1e-6);
}

TEST(CurrentBasedActuatorTest, StandstillBeforeTheOtherDirection) {
  auto a = make();
  a.set_position(0.5f);
  // The first run after a restart does not wait, also right after the boot.
  uint32_t now = 10;
  a.move_to(now, 0.0f);
  EXPECT_TRUE(a.motion() == Motion::MOTION_CLOSE);
  a.stop(now += 100);
  // The same direction does not wait.
  a.move_to(now += 10, 0.0f);
  EXPECT_TRUE(a.motion() == Motion::MOTION_CLOSE);
  a.stop(now += 100);
  // The other one waits for the rest of the time; the standstill counts from the stop, not from the command.
  a.move_to(now += 100, 1.0f);
  EXPECT_TRUE(a.motion() == Motion::MOTION_STOP);
  EXPECT_TRUE(a.is_waiting());
  EXPECT_EQ(a.wait_left(now), 200u);
  a.move_to(now += 100, 0.9f);
  EXPECT_EQ(a.wait_left(now), 100u);
  a.start_waiting(now += 100);
  EXPECT_TRUE(a.motion() == Motion::MOTION_OPEN);
  // After a standstill of at least the wait time the other direction starts at once.
  a.stop(now += 100);
  a.move_to(now + 300, 0.0f);
  EXPECT_TRUE(a.motion() == Motion::MOTION_CLOSE);
}

TEST(CurrentBasedActuatorTest, CommandReplacesTheWaitingRun) {
  for (int command = 0; command < 4; command++) {
    auto a = make();
    a.set_position(0.5f);
    uint32_t now = 0;
    a.move_to(now, 1.0f);
    run(a, now, 1000, RUN, OFF);
    a.move_to(now, 0.0f);
    ASSERT_TRUE(a.is_waiting());
    if (command == 0) {
      a.stop(now += 10);
    } else if (command == 1) {
      a.toggle(now += 10);
    } else if (command == 2) {
      a.move_to(now += 10, a.position());
    } else {
      a.move_to(now += 10, 1.0f);  // back in the direction of the last run: no reason to wait
    }
    EXPECT_FALSE(a.is_waiting()) << command;
    a.start_waiting(now + 300);
    EXPECT_TRUE(a.motion() == (command == 3 ? Motion::MOTION_OPEN : Motion::MOTION_STOP)) << command;
  }
}

TEST(CurrentBasedActuatorTest, RunAndStandstillCountFromTheEndOfTheAction) {
  auto a = make();
  a.set_position(0.0f);
  a.move_to(1000, 0.5f);
  a.action_done(3000);  // the open action blocked for 2 s
  // The loop clock may still be at the time of the command.
  Step s = loop_at(a, 1000, OFF, OFF);
  EXPECT_TRUE(s.event == Event::EVENT_NONE);
  EXPECT_TRUE(s.publish == Publish::PUBLISH_NONE);
  EXPECT_EQ(a.position(), 0.0f);
  // start_sensing_delay is not over, although 2.4 s have passed since the command.
  s = loop_at(a, 3400, OFF, OFF);
  EXPECT_TRUE(s.event == Event::EVENT_NONE);
  EXPECT_TRUE(s.publish == Publish::PUBLISH_NONE);
  EXPECT_NEAR(a.position(), 0.04, 1e-3);
  s = loop_at(a, 4000, RUN, OFF);
  EXPECT_NEAR(a.position(), 0.1, 1e-3);
  a.move_to(4000, 0.0f);
  a.action_done(5000);  // the stop action blocked for 1 s
  EXPECT_EQ(a.wait_left(4000), 300u);
  EXPECT_EQ(a.wait_left(5100), 200u);
}

TEST(CurrentBasedActuatorTest, CommandToCurrentPosition) {
  auto a = make();
  a.set_position(0.5f);
  uint32_t now = 0;
  Step s = a.move_to(now, 0.503f);
  EXPECT_TRUE(a.motion() == Motion::MOTION_STOP);
  EXPECT_TRUE(s.publish == Publish::PUBLISH_NONE);
  // While moving it means "stop here".
  a.move_to(now, 1.0f);
  run(a, now, 1000, RUN, OFF);
  s = a.move_to(now, a.position() + 0.003f);
  EXPECT_TRUE(s.from == Motion::MOTION_OPEN);
  EXPECT_TRUE(a.motion() == Motion::MOTION_STOP);
  EXPECT_TRUE(s.publish == Publish::PUBLISH_STATE);
}

TEST(CurrentBasedActuatorTest, StepsOfOnePercentMove) {
  auto a = make();
  a.set_position(0.5f);
  uint32_t now = 0;
  for (int i = 1; i <= 5; i++) {
    a.move_to(now, 0.5f + i * 0.01f);
    ASSERT_TRUE(a.motion() == Motion::MOTION_OPEN) << i;
    Step s = run(a, now, 1000, RUN, OFF);
    EXPECT_TRUE(s.event == Event::EVENT_TARGET_REACHED) << i;
  }
  EXPECT_NEAR(a.position(), 0.55, 2e-3);
}

// 50 ms are 2.5 % of a stroke of 2 s: shorter runs are not worth switching the relays
TEST(CurrentBasedActuatorTest, NoRunShorterThanTheMinimum) {
  auto a = make();
  a.config.open_duration = 2000;
  a.config.close_duration = 1000;
  a.set_position(0.5f);
  a.move_to(0, 0.52f);
  EXPECT_TRUE(a.motion() == Motion::MOTION_STOP);
  a.move_to(0, 0.46f);  // 40 ms of the 1 s to close
  EXPECT_TRUE(a.motion() == Motion::MOTION_STOP);
  a.move_to(0, 0.53f);
  EXPECT_TRUE(a.motion() == Motion::MOTION_OPEN);
}

// The estimate stays between 1 % and 99 %, so a target beyond must not run on into the end switch
TEST(CurrentBasedActuatorTest, TargetNextToAnEndStopsBeforeIt) {
  auto a = make();
  a.set_position(0.9f);
  uint32_t now = 0;
  a.move_to(now, 0.996f);
  Step s = run(a, now, 3000, RUN, OFF);
  EXPECT_TRUE(s.event == Event::EVENT_TARGET_REACHED);
  EXPECT_NEAR(a.position(), 0.99, 1e-3);
  a.move_to(now, 0.996f);
  EXPECT_TRUE(a.motion() == Motion::MOTION_STOP);
}

// A controller sends its target again and again: start_sensing_delay and max_duration count from the first command
TEST(CurrentBasedActuatorTest, RepeatedCommandKeepsTheStartOfTheRun) {
  auto a = make();
  a.config.max_duration = 15000;
  a.set_position(0.0f);
  uint32_t now = 0;
  Step s{Motion::MOTION_STOP};
  while (now < 20000 && s.event == Event::EVENT_NONE) {
    a.move_to(now, 1.0f);
    s = run(a, now, 200, RUN, OFF);
  }
  EXPECT_TRUE(s.event == Event::EVENT_END_NOT_DETECTED);
  EXPECT_NEAR(now, 15010, 10);
}

TEST(CurrentBasedActuatorTest, MaxDurationWhileClosingReachesTheEnd) {
  auto a = make();
  a.config.max_duration = 25000;
  a.set_position(0.9f);
  uint32_t now = 0;
  a.move_to(now, 0.0f);
  Step s = run(a, now, 24000, OFF, RUN);
  EXPECT_TRUE(s.event == Event::EVENT_NONE);
  EXPECT_NEAR(a.position(), 0.01, 1e-6);  // not reported as closed before the end is confirmed
  s = run(a, now, 2000, OFF, RUN);
  EXPECT_TRUE(s.event == Event::EVENT_END_NOT_DETECTED);
  EXPECT_EQ(a.position(), 0.0f);
  a.move_to(now + 1000, 0.0f);
  EXPECT_TRUE(a.motion() == Motion::MOTION_STOP);
}

// Without one reading in the run nothing says that the motor ran: max_duration must not confirm the end
TEST(CurrentBasedActuatorTest, MaxDurationWithoutAReadingIsNoEnd) {
  for (const bool opening : {true, false}) {
    auto a = make();
    a.config.open_duration = 2000;
    a.config.close_duration = 2000;
    a.config.max_duration = 3000;
    a.config.sensor_timeout = 5000;
    a.set_position(0.5f);
    uint32_t now = 1000;
    a.move_to(now, opening ? 1.0f : 0.0f);
    const Reading old{RUN, 900};
    Step s = run_with(a, now, 4000, old, old);
    EXPECT_TRUE(s.event == Event::EVENT_NO_READING);
    EXPECT_NEAR(now, 4010, 1);
    EXPECT_NEAR(a.position(), opening ? 0.99 : 0.01, 1e-6);
    // Not confirmed: the command drives again.
    a.move_to(now, opening ? 1.0f : 0.0f);
    EXPECT_TRUE(a.motion() != Motion::MOTION_STOP);
  }
}

TEST(CurrentBasedActuatorTest, StopAndToggle) {
  auto a = make();
  a.set_position(0.5f);
  uint32_t now = 0;
  // Before the first run toggle from the middle closes (as the cover does).
  a.toggle(now);
  EXPECT_TRUE(a.motion() == Motion::MOTION_CLOSE);
  EXPECT_NEAR(a.target(), 0.0, 1e-6);
  run(a, now, 1000, OFF, RUN);
  Step s = a.toggle(now);
  EXPECT_TRUE(s.from == Motion::MOTION_CLOSE);
  EXPECT_TRUE(a.motion() == Motion::MOTION_STOP);
  EXPECT_TRUE(s.publish == Publish::PUBLISH_STATE);
  a.toggle(now += 300);
  EXPECT_TRUE(a.motion() == Motion::MOTION_OPEN);
  EXPECT_NEAR(a.target(), 1.0, 1e-6);
  s = a.stop(now + 100);
  EXPECT_TRUE(a.motion() == Motion::MOTION_STOP);
  EXPECT_TRUE(s.publish == Publish::PUBLISH_STATE);
  // From fully closed, toggle opens.
  a.set_position(0.0f);
  a.toggle(now + 400);
  EXPECT_TRUE(a.motion() == Motion::MOTION_OPEN);
}

TEST(CurrentBasedActuatorTest, IdleLoopDoesNothing) {
  auto a = make();
  a.set_position(0.3f);
  Step s = loop_at(a, 5000, RUN, RUN);
  EXPECT_TRUE(s.event == Event::EVENT_NONE);
  EXPECT_TRUE(s.publish == Publish::PUBLISH_NONE);
  EXPECT_TRUE(a.motion() == Motion::MOTION_STOP);
  EXPECT_EQ(a.position(), 0.3f);
}

TEST(CurrentBasedActuatorTest, ProgressPublishedEverySecond) {
  auto a = make();
  a.set_position(0.0f);
  uint32_t now = 0;
  a.move_to(now, 1.0f);
  int progress = 0;
  for (int i = 0; i < 300; i++) {
    Step s = loop_at(a, now += 10, RUN, OFF);
    if (s.publish == Publish::PUBLISH_PROGRESS)
      progress++;
  }
  EXPECT_EQ(progress, 2);  // after 1.01 s and 2.02 s
}

TEST(CurrentBasedActuatorTest, RestoredPositionIsClamped) {
  auto a = make();
  a.set_position(1.5f);
  EXPECT_EQ(a.position(), 1.0f);
  a.set_position(-0.5f);
  EXPECT_EQ(a.position(), 0.0f);
  a.set_position(NAN);
  EXPECT_EQ(a.position(), 0.5f);
}

TEST(CurrentBasedActuatorTest, UnconfirmedEndPositionDrivesIntoEndSwitch) {
  // Restored as closed, but the valve may be elsewhere: "close" drives until the current confirms it.
  auto a = make();
  a.set_position(0.0f);
  uint32_t now = 0;
  a.move_to(now, -3.0f);  // clamped to closed
  EXPECT_TRUE(a.motion() == Motion::MOTION_CLOSE);
  Step s = run(a, now, 3000, OFF, RUN);
  EXPECT_TRUE(s.event == Event::EVENT_NONE);
  s = run(a, now, 1000, OFF, OFF);
  EXPECT_TRUE(s.event == Event::EVENT_END_REACHED);
  // Confirmed now: repeating the command does not start the motor again.
  s = a.move_to(now, 0.0f);
  EXPECT_TRUE(a.motion() == Motion::MOTION_STOP);
  EXPECT_TRUE(s.publish == Publish::PUBLISH_NONE);
  // After any other run the end position needs confirming again.
  a.move_to(now, 0.004f);  // within tolerance of an intermediate target: no run
  EXPECT_TRUE(a.motion() == Motion::MOTION_STOP);
  a.move_to(now += 300, 0.5f);
  a.stop(now);
  a.move_to(now += 300, 0.0f);
  EXPECT_TRUE(a.motion() == Motion::MOTION_CLOSE);
  // So does a position that is set.
  s = run(a, now, 1000, OFF, OFF);
  EXPECT_TRUE(s.event == Event::EVENT_END_REACHED);
  a.set_position(0.0f);
  a.move_to(now, 0.0f);
  EXPECT_TRUE(a.motion() == Motion::MOTION_CLOSE);
}

TEST(CurrentBasedActuatorTest, CommandToEndWhileEstimateIsThereKeepsRunning) {
  // Opening, estimate clamped at 1.0, end switch not reached yet: "open" again must not stop the motor.
  auto a = make();
  a.set_position(0.9f);
  uint32_t now = 0;
  a.move_to(now, 1.0f);
  run(a, now, 3000, RUN, OFF);
  EXPECT_NEAR(a.position(), 0.99, 1e-6);
  a.move_to(now, 1.0f);
  EXPECT_TRUE(a.motion() == Motion::MOTION_OPEN);
}

TEST(CurrentBasedActuatorTest, StaleReadingFromBeforeTheRunIsNoEndPosition) {
  // A slow sensor: its last reading (0 A, idle) is from before the run. The second start is 256 ms before millis()
  // overflows.
  for (const uint32_t start : {1000u, 0xFFFFFF00u}) {
    auto a = make();
    a.config.max_duration = 15000;
    a.config.sensor_timeout = 2000;
    a.set_position(0.5f);
    uint32_t now = start;
    a.move_to(now, 1.0f);
    Step s = run_with(a, now, 1000, Reading{OFF, start - 100}, Reading{OFF, start - 100});
    EXPECT_TRUE(s.event == Event::EVENT_NONE);
    EXPECT_NEAR(a.position(), 0.6, 1e-3);
    // A reading during start_sensing_delay (inrush) does not count either.
    s = run_with(a, now, 100, Reading{BLOCK, start + 400}, Reading{OFF, start + 400});
    EXPECT_TRUE(s.event == Event::EVENT_NONE);
    // The first reading after the delay is judged at once.
    s = loop_at(a, now += 10, RUN, OFF);
    EXPECT_TRUE(s.event == Event::EVENT_NONE);
    s = loop_at(a, now + 10, OFF, OFF);
    EXPECT_TRUE(s.event == Event::EVENT_END_REACHED);
  }
}

TEST(CurrentBasedActuatorTest, SilentSensorStopsAfterSensorTimeout) {
  struct Case {
    uint32_t taken;
    uint32_t runs_until;
  };
  // A reading during the inrush does not count, so the time runs from the end of start_sensing_delay
  for (const Case &c : {Case{100, 2500}, Case{1000, 3000}}) {
    auto a = make();
    a.config.sensor_timeout = 2000;
    a.set_position(0.5f);
    uint32_t now = 0;
    a.move_to(now, 1.0f);
    const Reading open{RUN, c.taken};
    const Reading close{OFF, c.taken};
    EXPECT_TRUE(run_with(a, now, c.runs_until, open, close).event == Event::EVENT_NONE);
    EXPECT_TRUE(a.loop(now + 10, open, close).event == Event::EVENT_NO_READING);
    EXPECT_TRUE(a.motion() == Motion::MOTION_STOP);
    EXPECT_NEAR(a.position(), 0.5 + (c.runs_until + 10) / 10000.0, 1e-3);  // not the end position
  }
}

TEST(CurrentBasedActuatorTest, ReadingFromBeforeTheRunIsNoMalfunction) {
  // After a change of direction the other sensor may still hold the current of the run before.
  auto a = make();
  a.set_position(0.5f);
  uint32_t now = 0;
  a.move_to(now, 1.0f);
  run(a, now, 1000, RUN, OFF);
  const Reading old_open{RUN, now};
  a.move_to(now, 0.0f);
  a.start_waiting(now += 300);
  Step s = run_with(a, now, 1000, old_open, Reading{OFF, 0});
  EXPECT_TRUE(s.event == Event::EVENT_NONE);
  now += 10;
  s = a.loop(now, old_open, Reading{RUN, now});
  EXPECT_TRUE(s.event == Event::EVENT_NONE);
  EXPECT_TRUE(a.motion() == Motion::MOTION_CLOSE);
  // A reading of the other circuit taken during this run does count.
  s = loop_at(a, now + 10, RUN, RUN);
  EXPECT_TRUE(s.event == Event::EVENT_MALFUNCTION);
}

TEST(CurrentBasedActuatorTest, ReadingInTheSameMsAsTheStartDoesNotCount) {
  auto a = make();
  a.config.start_sensing_delay = 0;
  a.config.sensor_timeout = 2000;
  a.set_position(0.5f);
  uint32_t now = 1000;
  a.move_to(now, 1.0f);
  // Published while the command was handled: from before the motor ran.
  Step s = run_with(a, now, 100, Reading{OFF, 1000}, Reading{OFF, 1000});
  EXPECT_TRUE(s.event == Event::EVENT_NONE);
  s = loop_at(a, now + 10, OFF, OFF);
  EXPECT_TRUE(s.event == Event::EVENT_END_REACHED);
}

// The rollback never drives into the end switch, however long it is
TEST(CurrentBasedActuatorTest, RollbackPastAnEndStopsBeforeIt) {
  for (const bool opening : {true, false}) {
    auto a = make();
    a.config.obstacle_rollback = 1.0f;
    a.set_position(0.5f);
    uint32_t now = 0;
    a.move_to(now, opening ? 1.0f : 0.0f);
    ASSERT_TRUE(loop_at(a, now += 1000, opening ? BLOCK : OFF, opening ? OFF : BLOCK).event == Event::EVENT_BLOCKED);
    a.start_waiting(now += 300);
    EXPECT_TRUE(run(a, now, 30000, opening ? OFF : RUN, opening ? RUN : OFF).event == Event::EVENT_TARGET_REACHED);
    EXPECT_NEAR(a.position(), opening ? 0.01 : 0.99, 1e-3);
  }
}

TEST(CurrentBasedActuatorTest, NoRollbackWithoutRoom) {
  auto a = make();
  a.set_position(0.0f);
  uint32_t now = 0;
  a.move_to(now, 1.0f);
  a.config.open_duration = 600000;  // still below 1 % when the obstacle is seen
  ASSERT_TRUE(loop_at(a, now + 1000, BLOCK, OFF).event == Event::EVENT_BLOCKED);
  EXPECT_FALSE(a.is_waiting());
}

// Sensors publish one after the other: the end waits for the first reading of the other circuit, but not forever
TEST(CurrentBasedActuatorTest, EndWaitsForTheOtherSensor) {
  for (const bool repeats : {true, false}) {  // a sensor may report only changes
    auto a = make();
    a.config.sensor_timeout = 2000;
    a.set_position(0.5f);
    uint32_t now = 1000;
    a.move_to(now, 1.0f);
    const Reading silent{NAN, 0};
    now += 1000;
    EXPECT_TRUE(a.loop(now, Reading{OFF, now}, silent).event == Event::EVENT_NONE);
    const uint32_t first = now;
    now += 2010;
    EXPECT_TRUE(a.loop(now, Reading{OFF, repeats ? now : first}, silent).event == Event::EVENT_END_REACHED);
  }
}

TEST(CurrentBasedActuatorTest, MaxDurationEndsTheWaitForTheOtherSensor) {
  auto a = make();
  const uint32_t max = 15000;
  a.config.sensor_timeout = 60000;
  a.config.max_duration = max;
  a.set_position(0.5f);
  a.move_to(0, 1.0f);
  EXPECT_TRUE(a.loop(max, Reading{OFF, max}, Reading{NAN, 0}).event == Event::EVENT_NONE);
  EXPECT_TRUE(a.loop(max + 1, Reading{OFF, max}, Reading{NAN, 0}).event == Event::EVENT_END_REACHED);
}

// The reading without current at an end must not count for the next run
TEST(CurrentBasedActuatorTest, ShortRunAwayFromAnEndStopsAtItsTarget) {
  auto a = make();
  a.set_position(0.5f);
  a.move_to(0, 0.0f);
  ASSERT_TRUE(loop_at(a, 1000, OFF, OFF).event == Event::EVENT_END_REACHED);
  a.move_to(5000, 0.03f);
  EXPECT_TRUE(a.loop(5310, Reading{OFF, 1000}, Reading{OFF, 1000}).event == Event::EVENT_TARGET_REACHED);
}

// A short gap in the current must not keep the valve from stopping at its target
TEST(CurrentBasedActuatorTest, CurrentAfterAGapContinuesTheRun) {
  auto a = make();
  a.config.sensor_timeout = 5000;
  a.set_position(0.2f);
  a.move_to(1000, 0.5f);
  const Reading silent{NAN, 0};
  EXPECT_TRUE(a.loop(2000, Reading{OFF, 2000}, silent).event == Event::EVENT_NONE);
  EXPECT_TRUE(a.loop(2100, Reading{RUN, 2100}, silent).event == Event::EVENT_NONE);
  EXPECT_TRUE(a.loop(5000, Reading{RUN, 5000}, silent).event == Event::EVENT_TARGET_REACHED);
}

// Both sensors show a normal run. Then the open circuit reads zero and only after it the close circuit its current.
TEST(CurrentBasedActuatorTest, EndNeedsAReadingOfTheSameUpdate) {
  for (const bool opening : {true, false}) {
    for (const bool other_carries_current : {true, false}) {
      auto a = make();
      a.config.sensor_timeout = 5000;
      a.set_position(0.5f);
      a.move_to(1000, opening ? 1.0f : 0.0f);
      const auto loop = [&](uint32_t now, Reading own, Reading other) {
        return a.loop(now, opening ? own : other, opening ? other : own).event;
      };
      const Reading old{OFF, 2001};
      EXPECT_TRUE(loop(2001, Reading{RUN, 2000}, old) == Event::EVENT_NONE);
      EXPECT_TRUE(loop(3000, Reading{OFF, 3000}, old) == Event::EVENT_NONE);
      EXPECT_TRUE(loop(3001, Reading{OFF, 3000}, Reading{other_carries_current ? RUN : OFF, 3001}) ==
                  (other_carries_current ? Event::EVENT_MALFUNCTION : Event::EVENT_END_REACHED));
    }
  }
}

// An older reading or NaN says nothing about the other circuit at the end, no matter how fast the sensors are
TEST(CurrentBasedActuatorTest, EndNeedsAValidReadingThatIsNotOlder) {
  auto a = make();
  a.config.sensor_timeout = 5000;
  a.set_position(0.5f);
  a.move_to(1000, 1.0f);
  const Reading zero{OFF, 2000};
  EXPECT_TRUE(a.loop(2000, zero, Reading{OFF, 1980}).event == Event::EVENT_NONE);
  EXPECT_TRUE(a.loop(2000, zero, Reading{NAN, 2000}).event == Event::EVENT_NONE);
  EXPECT_TRUE(a.loop(2000, zero, Reading{OFF, 2000}).event == Event::EVENT_END_REACHED);
}

// Without current the target is not reached: the check of the other circuit goes on, then the end counts
TEST(CurrentBasedActuatorTest, NoCurrentAtTheTargetIsTheEnd) {
  auto a = make();
  a.config.sensor_timeout = 5000;
  a.set_position(0.2f);
  uint32_t now = 1000;
  a.move_to(now, 0.5f);
  now = 5000;
  EXPECT_TRUE(a.loop(now, Reading{OFF, now}, Reading{OFF, 0}).event == Event::EVENT_NONE);
  now = 5500;
  EXPECT_TRUE(a.loop(now, Reading{OFF, now}, Reading{OFF, now}).event == Event::EVENT_END_REACHED);
  EXPECT_EQ(a.position(), 1.0f);
}

TEST(CurrentBasedActuatorTest, BlockedMotorDoesNotMoveDuringTheStopAction) {
  auto a = make();
  a.config.obstacle_rollback = 0.0f;
  a.set_position(0.5f);
  a.move_to(0, 1.0f);
  ASSERT_TRUE(loop_at(a, 1000, BLOCK, OFF).event == Event::EVENT_BLOCKED);
  a.action_done(1500);
  EXPECT_NEAR(a.position(), 0.6, 1e-6);
}

// A slow actuator judged every ms ends at its target: rounding errors do not add up
TEST(CurrentBasedActuatorTest, ManySmallStepsDoNotDrift) {
  auto a = make();
  a.config.open_duration = 1800000;
  a.config.max_duration = 2000000;
  a.set_position(0.1f);
  uint32_t now = 0;
  a.move_to(now, 0.55f);
  while (now < 1000000 && loop_at(a, now + 1, RUN, OFF).event == Event::EVENT_NONE)
    now++;
  EXPECT_NEAR(now, 810000u, 5u);
  EXPECT_NEAR(a.position(), 0.55f, 1e-5f);
}

// A stop in the same loop as an open action that blocked: the loop clock is still at the start of the action
TEST(CurrentBasedActuatorTest, StopRightAfterABlockingActionHasNotMoved) {
  auto a = make();
  a.set_position(0.5f);
  a.move_to(1000, 1.0f);
  a.action_done(3000);
  a.stop(1000);
  a.action_done(3000);
  EXPECT_NEAR(a.position(), 0.5f, 1e-6f);
}

}  // namespace esphome::current_based::testing
