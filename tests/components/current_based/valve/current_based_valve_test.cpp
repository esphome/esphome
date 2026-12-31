#include <gtest/gtest.h>

#include <cmath>
#include <string>

#include "esphome/components/current_based/valve/current_based_valve.h"
#include "esphome/core/application.h"
#include "esphome/core/automation.h"
#include "esphome/core/hal.h"
#include "../run_scheduler.h"

namespace esphome::current_based::testing {

using valve::VALVE_CLOSED;
using valve::VALVE_OPEN;
using valve::VALVE_OPERATION_CLOSING;
using valve::VALVE_OPERATION_IDLE;
using valve::VALVE_OPERATION_OPENING;

namespace {

// The two motor relays switched by the valve's actions, and what else the actions saw
struct Relays {
  bool open{false};
  bool close{false};
  bool both_on{false};  // both relays were on at the same time
  int stops{0};
  int malfunctions{0};
};

enum class StopSends : uint8_t { STOP_SENDS_NOTHING, STOP_SENDS_POSITION, STOP_SENDS_STOP };

Relays relays;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
// A command the next stop action sends once, as an automation on the stop action might
StopSends stop_sends = StopSends::STOP_SENDS_NOTHING;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
float stop_position = 0.0f;                            // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
CurrentBasedValve *stop_valve = nullptr;               // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
sensor::Sensor *open_updates = nullptr;                // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
uint32_t open_blocks_ms = 0;                           // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
uint32_t stop_blocks_ms = 0;                           // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
uint32_t stop_blocks_after_ms = 0;                     // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

void relay_open(TriggerTargetOp op) {
  if (op == TriggerTargetOp::TRIGGER_TARGET_OP_STOP)
    return;
  delay(open_blocks_ms);
  if (open_updates != nullptr)
    open_updates->publish_state(0.0f);
  relays.open = true;
  relays.both_on |= relays.close;
}

void relay_close(TriggerTargetOp op) {
  if (op == TriggerTargetOp::TRIGGER_TARGET_OP_STOP)
    return;
  relays.close = true;
  relays.both_on |= relays.open;
}

void relay_stop(TriggerTargetOp op) {
  if (op == TriggerTargetOp::TRIGGER_TARGET_OP_STOP)
    return;
  delay(stop_blocks_ms);
  relays.open = false;
  relays.close = false;
  relays.stops++;
  const StopSends sends = stop_sends;
  stop_sends = StopSends::STOP_SENDS_NOTHING;
  if (sends == StopSends::STOP_SENDS_POSITION) {
    stop_valve->make_call().set_position(stop_position).perform();
  } else if (sends == StopSends::STOP_SENDS_STOP) {
    stop_valve->make_call().set_stop(true).perform();
  }
  delay(stop_blocks_after_ms);
}

void malfunction() { relays.malfunctions++; }

std::string events;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

// Logs a trigger as the target's letter and a stop as '-' plus the letter
template<char NAME> void record(TriggerTargetOp op) {
  if (op == TriggerTargetOp::TRIGGER_TARGET_OP_STOP)
    events += '-';
  events += NAME;
}

}  // namespace

// Lets time pass without waiting for it: the clock stays the real one, the times the valve has stored move back
class ValveClockAccess {
 public:
  static void age(CurrentBasedValve &valve, uint32_t ms) {
    valve.actuator_.start_time_ -= ms;
    valve.actuator_.last_recompute_time_ -= ms;
    valve.actuator_.last_publish_time_ -= ms;
    valve.open_reading_time_ -= ms;
    valve.close_reading_time_ -= ms;
  }
  static bool cancel_start(CurrentBasedValve &valve) {
    return valve.cancel_timeout(CurrentBasedValve::START_TIMEOUT_ID);
  }
};

static constexpr float RUNNING = 0.6f;
static constexpr float LOW = 0.4f;  // above the moving threshold of close, below the one of open
static constexpr float BLOCKED = 1.0f;
static constexpr uint32_t WAIT_MS = 300;

class CurrentBasedValveTest : public ::testing::Test {
 protected:
  void SetUp() override {
    relays = {};
    stop_sends = StopSends::STOP_SENDS_NOTHING;
    stop_valve = &this->valve_;
    open_blocks_ms = 0;
    open_updates = nullptr;
    stop_blocks_ms = 0;
    stop_blocks_after_ms = 0;
    this->valve_.set_open_sensor(&this->open_sensor_);
    this->valve_.set_close_sensor(&this->close_sensor_);
    this->valve_.set_open_moving_current_threshold(0.5f);
    this->valve_.set_close_moving_current_threshold(0.3f);
    this->valve_.set_open_obstacle_current_threshold(0.8f);
    this->valve_.set_close_obstacle_current_threshold(0.7f);
    this->valve_.set_open_duration(10000);
    this->valve_.set_close_duration(10000);
    this->valve_.set_max_duration(15000);
    this->valve_.set_start_sensing_delay(500);
    this->valve_.set_sensor_timeout(2000);
    this->valve_.set_direction_change_wait_time(WAIT_MS);
    this->valve_.set_open_action(TriggerTarget<>(relay_open));
    this->valve_.set_close_action(TriggerTarget<>(relay_close));
    this->valve_.set_stop_action(TriggerTarget<>(relay_stop));
    this->set_clock_();
  }

  // A valve that is gone must not have a timeout left
  void TearDown() override { ValveClockAccess::cancel_start(this->valve_); }

  void record_actions_() {
    events.clear();
    this->valve_.set_open_action(TriggerTarget<>(record<'O'>));
    this->valve_.set_close_action(TriggerTarget<>(record<'C'>));
    this->valve_.set_stop_action(TriggerTarget<>(record<'S'>));
  }

  void set_clock_() { LoopBlockingGuard clock{nullptr, nullptr, millis()}; }

  // Runs setup(); afterwards call() runs the loop only while the valve has it enabled
  void setup_() { this->valve_.call(); }

  void save_position_(float position) {
    CurrentBasedValve before;
    sensor::Sensor open_sensor;  // setup() registers callbacks, so not the sensors of the fixture
    sensor::Sensor close_sensor;
    before.set_open_sensor(&open_sensor);
    before.set_close_sensor(&close_sensor);
    before.setup();
    before.position = position;
    before.publish_state();
  }

  // The position another valve with the same name restores
  float saved_position_() {
    CurrentBasedValve after;
    sensor::Sensor open_sensor;
    sensor::Sensor close_sensor;
    after.set_open_sensor(&open_sensor);
    after.set_close_sensor(&close_sensor);
    after.setup();
    return after.position;
  }

  // Lets time pass, publishes both readings and runs the loop as the application would
  void tick_(uint32_t ms, float open, float close) {
    ValveClockAccess::age(this->valve_, ms);
    this->set_clock_();
    this->open_sensor_.publish_state(open);
    this->close_sensor_.publish_state(close);
    this->valve_.call();
  }

  // Without a reading, as with a sensor that stopped reporting
  void tick_silent_(uint32_t ms) {
    ValveClockAccess::age(this->valve_, ms);
    this->set_clock_();
    this->valve_.call();
  }

  void command_(float position) {
    this->set_clock_();
    this->valve_.make_call().set_position(position).perform();
  }

  void stop_() {
    this->set_clock_();
    this->valve_.make_call().set_stop(true).perform();
  }

  void toggle_() {
    this->set_clock_();
    this->valve_.make_call().set_command_toggle().perform();
  }

  CurrentBasedValve valve_;
  sensor::Sensor open_sensor_;
  sensor::Sensor close_sensor_;
};

// The open action blocks and then reads the sensor before it switches the relay: that is no end position
TEST_F(CurrentBasedValveTest, ReadingFromTheActionIsNotJudged) {
  this->setup_();
  this->valve_.set_start_sensing_delay(50);
  open_blocks_ms = 100;
  open_updates = &this->open_sensor_;
  this->command_(VALVE_OPEN);
  EXPECT_EQ(this->valve_.current_operation, VALVE_OPERATION_OPENING);
  EXPECT_EQ(relays.stops, 0);
  EXPECT_NE(this->valve_.position, VALVE_OPEN);
}

TEST_F(CurrentBasedValveTest, EndIsReachedWhenTheCurrentDrops) {
  this->setup_();
  this->command_(1.0f);
  EXPECT_TRUE(relays.open);
  this->tick_(1000, RUNNING, 0.0f);
  EXPECT_EQ(this->valve_.current_operation, VALVE_OPERATION_OPENING);
  this->tick_(1000, 0.0f, 0.0f);
  EXPECT_EQ(this->valve_.current_operation, VALVE_OPERATION_IDLE);
  EXPECT_EQ(this->valve_.position, VALVE_OPEN);
  EXPECT_FALSE(relays.open);
}

TEST_F(CurrentBasedValveTest, EachDirectionHasItsMovingThreshold) {
  this->setup_();
  this->command_(0.0f);
  this->tick_(1000, 0.0f, LOW);
  EXPECT_EQ(this->valve_.current_operation, VALVE_OPERATION_CLOSING);
  this->stop_();
  this->tick_silent_(1000);
  this->command_(1.0f);
  this->tick_(1000, LOW, 0.0f);
  EXPECT_EQ(this->valve_.position, VALVE_OPEN);
}

TEST_F(CurrentBasedValveTest, StopEndsARun) {
  this->setup_();
  this->command_(1.0f);
  this->tick_(1000, RUNNING, 0.0f);
  this->stop_();
  EXPECT_EQ(this->valve_.current_operation, VALVE_OPERATION_IDLE);
  EXPECT_FALSE(relays.open);
  EXPECT_NEAR(this->valve_.position, 0.6f, 0.01f);
}

TEST_F(CurrentBasedValveTest, ToggleStartsAndStops) {
  this->setup_();
  this->toggle_();
  EXPECT_TRUE(relays.close);
  this->tick_(1000, 0.0f, RUNNING);
  this->toggle_();
  EXPECT_FALSE(relays.close);
  EXPECT_EQ(this->valve_.current_operation, VALVE_OPERATION_IDLE);
}

// Only the loop can end this run: no new reading arrives when it is over
TEST_F(CurrentBasedValveTest, IntermediateTargetIsReachedByTheLoop) {
  this->setup_();
  this->command_(0.7f);
  this->tick_(1500, RUNNING, 0.0f);
  EXPECT_TRUE(relays.open);
  this->tick_silent_(600);
  EXPECT_FALSE(relays.open);
  EXPECT_NEAR(this->valve_.position, 0.71f, 0.01f);
}

TEST_F(CurrentBasedValveTest, MaxDurationStopsWhileTheCurrentFlows) {
  this->setup_();
  this->command_(1.0f);
  for (int i = 0; i < 14; i++)
    this->tick_(1000, RUNNING, 0.0f);
  EXPECT_TRUE(relays.open);
  EXPECT_LT(this->valve_.position, VALVE_OPEN);
  this->tick_(1100, RUNNING, 0.0f);
  EXPECT_FALSE(relays.open);
  EXPECT_EQ(this->valve_.position, VALVE_OPEN);
}

TEST_F(CurrentBasedValveTest, CurrentIsNotJudgedDuringStartSensingDelay) {
  this->setup_();
  this->command_(1.0f);
  this->tick_(300, 0.0f, 0.0f);
  EXPECT_TRUE(relays.open);
}

// A change of direction stops first and pauses, so both relays are never on at once
TEST_F(CurrentBasedValveTest, ChangeOfDirectionWaits) {
  this->setup_();
  this->command_(1.0f);
  this->tick_(1000, RUNNING, 0.0f);
  this->command_(0.0f);
  EXPECT_EQ(this->valve_.current_operation, VALVE_OPERATION_IDLE);
  EXPECT_EQ(relays.stops, 1);
  EXPECT_FALSE(relays.open);
  EXPECT_FALSE(relays.close);
  run_scheduler(WAIT_MS / 2);
  EXPECT_FALSE(relays.close);
  run_scheduler(WAIT_MS);
  EXPECT_EQ(this->valve_.current_operation, VALVE_OPERATION_CLOSING);
  EXPECT_TRUE(relays.close);
  EXPECT_FALSE(relays.both_on);
  // The loop runs again
  this->tick_(1000, 0.0f, RUNNING);
  EXPECT_NEAR(this->valve_.position, 0.5f, 0.02f);
}

TEST_F(CurrentBasedValveTest, StopsThePreviousActionBeforeTheNextOne) {
  this->record_actions_();
  this->setup_();
  this->command_(1.0f);
  this->command_(0.0f);
  EXPECT_EQ(events, "O-OS");
  run_scheduler(WAIT_MS + 20);
  EXPECT_EQ(events, "O-OS-SC");
  this->stop_();
  EXPECT_EQ(events, "O-OS-SC-CS");
}

TEST_F(CurrentBasedValveTest, OppositeCommandAfterAStopWaits) {
  this->setup_();
  this->command_(1.0f);
  this->tick_(1000, RUNNING, 0.0f);
  this->stop_();
  this->command_(0.0f);
  EXPECT_FALSE(relays.close);
  run_scheduler(WAIT_MS + 20);
  EXPECT_TRUE(relays.close);
}

TEST_F(CurrentBasedValveTest, ChangeOfDirectionWithoutWaitTime) {
  this->valve_.set_direction_change_wait_time(0);
  this->setup_();
  this->command_(1.0f);
  this->tick_(1000, RUNNING, 0.0f);
  this->command_(0.0f);
  run_scheduler(0);
  EXPECT_EQ(relays.stops, 1);
  EXPECT_TRUE(relays.close);
  EXPECT_FALSE(relays.both_on);
}

TEST_F(CurrentBasedValveTest, FirstRunAfterARestartDoesNotWait) {
  this->valve_.set_direction_change_wait_time(UINT32_MAX / 2);
  this->setup_();
  this->command_(0.0f);
  EXPECT_TRUE(relays.close);
}

TEST_F(CurrentBasedValveTest, ToggleStopsAWaitingRun) {
  this->setup_();
  this->command_(1.0f);
  this->tick_(1000, RUNNING, 0.0f);
  this->command_(0.0f);
  this->toggle_();
  run_scheduler(WAIT_MS + 20);
  EXPECT_FALSE(relays.open);
  EXPECT_FALSE(relays.close);
}

// The motor starts when the action is done: the time it blocks counts neither as movement nor as sensing delay
TEST_F(CurrentBasedValveTest, BlockingOpenActionDoesNotCountAsMovement) {
  this->valve_.set_start_sensing_delay(150);
  this->setup_();
  open_blocks_ms = 200;
  this->command_(1.0f);
  this->tick_(0, 0.0f, 0.0f);
  EXPECT_EQ(this->valve_.current_operation, VALVE_OPERATION_OPENING);
  EXPECT_NEAR(this->valve_.position, 0.5f, 0.015f);
}

TEST_F(CurrentBasedValveTest, BlockingStopActionDoesNotShortenTheWait) {
  this->setup_();
  this->command_(1.0f);
  this->tick_(1000, RUNNING, 0.0f);
  stop_blocks_ms = WAIT_MS + 20;
  this->command_(0.0f);
  run_scheduler(WAIT_MS / 2);
  EXPECT_FALSE(relays.close);
  run_scheduler(WAIT_MS);
  EXPECT_TRUE(relays.close);
}

// The stop action of a change of direction sends a command back to the old direction: only that one is driven
TEST_F(CurrentBasedValveTest, CommandFromTheStopActionReplacesTheChangeOfDirection) {
  this->setup_();
  this->command_(1.0f);
  this->tick_(1000, RUNNING, 0.0f);
  stop_sends = StopSends::STOP_SENDS_POSITION;
  stop_position = 1.0f;
  this->command_(0.0f);
  run_scheduler(WAIT_MS + 20);
  EXPECT_EQ(this->valve_.current_operation, VALVE_OPERATION_OPENING);
  EXPECT_TRUE(relays.open);
  EXPECT_FALSE(relays.close);
  EXPECT_FALSE(relays.both_on);
}

// The run counts from its own start, not from the end of the stop action that sent the command
TEST_F(CurrentBasedValveTest, RunFromABlockingStopActionCountsFromItsStart) {
  this->setup_();
  this->command_(1.0f);
  this->tick_(1000, RUNNING, 0.0f);
  stop_sends = StopSends::STOP_SENDS_POSITION;
  stop_position = 1.0f;
  stop_blocks_after_ms = 150;
  this->command_(0.0f);
  EXPECT_TRUE(relays.open);
  const float position = this->valve_.position;
  this->tick_silent_(0);
  EXPECT_GT(this->valve_.position - position, 0.012f);
}

TEST_F(CurrentBasedValveTest, SameCommandFromTheStopActionStillDrives) {
  this->setup_();
  this->command_(1.0f);
  this->tick_(1000, RUNNING, 0.0f);
  stop_sends = StopSends::STOP_SENDS_POSITION;
  stop_position = 0.0f;
  this->command_(0.0f);
  run_scheduler(WAIT_MS + 20);
  EXPECT_EQ(this->valve_.current_operation, VALVE_OPERATION_CLOSING);
  EXPECT_TRUE(relays.close);
  EXPECT_FALSE(relays.both_on);
}

TEST_F(CurrentBasedValveTest, StopFromTheStopActionCancelsTheChangeOfDirection) {
  this->setup_();
  this->command_(1.0f);
  this->tick_(1000, RUNNING, 0.0f);
  stop_sends = StopSends::STOP_SENDS_STOP;
  this->command_(0.0f);
  run_scheduler(WAIT_MS + 20);
  EXPECT_EQ(this->valve_.current_operation, VALVE_OPERATION_IDLE);
  EXPECT_FALSE(relays.open);
  EXPECT_FALSE(relays.close);
}

TEST_F(CurrentBasedValveTest, StartOfARunIsPublishedAtOnce) {
  this->setup_();
  int published = 0;
  valve::ValveOperation operation = VALVE_OPERATION_IDLE;
  this->valve_.add_on_state_callback([&]() {
    published++;
    operation = this->valve_.current_operation;
  });
  this->command_(1.0f);
  EXPECT_EQ(published, 1);
  EXPECT_EQ(operation, VALVE_OPERATION_OPENING);
}

// The idle reading from before the start arrives after start_sensing_delay; it must not end the run
TEST_F(CurrentBasedValveTest, ReadingFromBeforeTheStartIsNotTheEnd) {
  this->setup_();
  this->open_sensor_.publish_state(0.0f);
  this->close_sensor_.publish_state(0.0f);
  this->command_(1.0f);
  this->tick_silent_(1000);
  EXPECT_EQ(this->valve_.current_operation, VALVE_OPERATION_OPENING);
  EXPECT_TRUE(relays.open);
}

TEST_F(CurrentBasedValveTest, MissingReadingStopsWithoutReachingTheEnd) {
  this->setup_();
  this->command_(1.0f);
  this->tick_(1000, RUNNING, 0.0f);
  this->tick_(100, NAN, 0.0f);
  EXPECT_EQ(this->valve_.current_operation, VALVE_OPERATION_IDLE);
  EXPECT_FALSE(relays.open);
  EXPECT_NEAR(this->valve_.position, 0.61f, 0.01f);
}

TEST_F(CurrentBasedValveTest, SilentSensorStopsAfterSensorTimeout) {
  this->setup_();
  this->command_(1.0f);
  this->tick_(1000, RUNNING, 0.0f);
  this->tick_silent_(1800);
  EXPECT_EQ(this->valve_.current_operation, VALVE_OPERATION_OPENING);
  this->tick_silent_(300);
  EXPECT_EQ(this->valve_.current_operation, VALVE_OPERATION_IDLE);
  EXPECT_FALSE(relays.open);
}

TEST_F(CurrentBasedValveTest, NanPositionIsIgnored) {
  this->setup_();
  this->command_(NAN);
  EXPECT_FALSE(relays.open);
  EXPECT_FALSE(relays.close);
  EXPECT_EQ(this->valve_.position, 0.5f);
}

// on_closed fires on every publish at the closed position, so leaving it publishes only once the estimate moved
TEST_F(CurrentBasedValveTest, LeavingAnEndPositionIsNotPublishedAsThatEnd) {
  this->setup_();
  this->command_(0.0f);
  this->tick_(1000, 0.0f, RUNNING);
  this->tick_(1000, 0.0f, 0.0f);
  ASSERT_EQ(this->valve_.position, VALVE_CLOSED);
  int published_closed = 0;
  this->valve_.add_on_state_callback([&]() {
    if (this->valve_.position == VALVE_CLOSED)
      published_closed++;
  });
  this->tick_silent_(1000);
  this->command_(0.5f);
  EXPECT_TRUE(relays.open);
  this->tick_(1000, RUNNING, 0.0f);
  EXPECT_EQ(published_closed, 0);
  EXPECT_GT(this->valve_.position, VALVE_CLOSED);
}

TEST_F(CurrentBasedValveTest, CurrentInTheOtherCircuitIsAMalfunction) {
  this->valve_.set_on_malfunction(malfunction);
  this->setup_();
  this->command_(1.0f);
  this->tick_(1000, RUNNING, RUNNING);
  EXPECT_EQ(relays.malfunctions, 1);
  EXPECT_EQ(this->valve_.current_operation, VALVE_OPERATION_IDLE);
  EXPECT_FALSE(relays.open);
}

TEST_F(CurrentBasedValveTest, MalfunctionActionRunsAfterTheStop) {
  this->record_actions_();
  this->valve_.set_on_malfunction([] { events += 'M'; });
  this->setup_();
  this->command_(1.0f);
  this->tick_(1000, RUNNING, RUNNING);
  EXPECT_EQ(events, "O-OSM");
}

// The callback is compiled in as soon as one cover or valve has a malfunction_action; this one has none
TEST_F(CurrentBasedValveTest, MalfunctionWithoutAnActionOnlyStops) {
  this->setup_();
  this->command_(1.0f);
  this->tick_(1000, RUNNING, RUNNING);
  EXPECT_FALSE(relays.open);
}

TEST_F(CurrentBasedValveTest, MalfunctionDetectionCanBeOff) {
  this->valve_.set_malfunction_detection(false);
  this->setup_();
  this->command_(1.0f);
  this->tick_(1000, RUNNING, RUNNING);
  EXPECT_TRUE(relays.open);
}

TEST_F(CurrentBasedValveTest, ObstacleRollsBackAfterTheWaitTime) {
  this->valve_.set_obstacle_rollback(0.1f);
  this->setup_();
  this->command_(1.0f);
  this->tick_(1000, BLOCKED, 0.0f);
  EXPECT_EQ(this->valve_.current_operation, VALVE_OPERATION_IDLE);
  EXPECT_FALSE(relays.open);
  EXPECT_FALSE(relays.close);
  run_scheduler(WAIT_MS / 2);
  EXPECT_FALSE(relays.close);
  run_scheduler(WAIT_MS);
  EXPECT_EQ(this->valve_.current_operation, VALVE_OPERATION_CLOSING);
  EXPECT_TRUE(relays.close);
}

TEST_F(CurrentBasedValveTest, ObstacleOnlyStopsWithoutARollback) {
  this->setup_();
  this->command_(0.0f);
  this->tick_(1000, 0.0f, 0.75f);
  EXPECT_FALSE(relays.close);
  run_scheduler(WAIT_MS + 20);
  EXPECT_FALSE(relays.open);
}

TEST_F(CurrentBasedValveTest, CommandReplacesTheRollback) {
  this->valve_.set_obstacle_rollback(0.1f);
  this->setup_();
  // A command after the obstacle
  this->command_(1.0f);
  this->tick_(1000, BLOCKED, 0.0f);
  this->stop_();
  run_scheduler(WAIT_MS + 20);
  EXPECT_FALSE(relays.close);
  // A command from the stop action
  this->command_(1.0f);
  stop_sends = StopSends::STOP_SENDS_STOP;
  this->tick_(1000, BLOCKED, 0.0f);
  run_scheduler(WAIT_MS + 20);
  EXPECT_FALSE(relays.open);
  EXPECT_FALSE(relays.close);
}

TEST_F(CurrentBasedValveTest, OnlyTheEndOfARunIsSaved) {
  this->setup_();
  this->command_(1.0f);
  this->tick_(1500, RUNNING, 0.0f);
  EXPECT_EQ(this->saved_position_(), 0.5f);  // nothing saved yet
  this->stop_();
  EXPECT_NEAR(this->saved_position_(), 0.65f, 0.01f);
}

TEST_F(CurrentBasedValveTest, RestoredPositionIsTheStartOfTheNextRun) {
  this->save_position_(0.81f);
  this->setup_();
  EXPECT_NEAR(this->valve_.position, 0.81f, 1e-5f);
  EXPECT_FALSE(relays.open || relays.close);
  this->command_(0.6f);
  EXPECT_TRUE(relays.close);
}

// on_boot runs before setup() already at its default priority
TEST_F(CurrentBasedValveTest, CommandBeforeSetupStartsFromTheRestoredPosition) {
  this->save_position_(0.81f);
  this->command_(0.6f);
  EXPECT_TRUE(relays.close);
  EXPECT_FALSE(relays.open);
  this->setup_();
  this->tick_(1000, 0.0f, RUNNING);
  EXPECT_NEAR(this->valve_.position, 0.71f, 0.01f);
  this->tick_(1200, 0.0f, RUNNING);
  EXPECT_FALSE(relays.close);
}

// The position a valve has without a saved one must not hide the command
TEST_F(CurrentBasedValveTest, CommandToTheMiddleBeforeSetupIsNotLost) {
  this->save_position_(0.81f);
  this->command_(0.5f);
  EXPECT_TRUE(relays.close);
}

TEST_F(CurrentBasedValveTest, CommandFromARestoreCallbackStartsFromTheRestoredPosition) {
  this->save_position_(0.81f);
  bool sent = false;
  this->valve_.add_on_state_callback([&]() {
    if (!sent) {
      sent = true;
      this->valve_.make_call().set_position(0.6f).perform();
    }
  });
  this->setup_();
  EXPECT_TRUE(relays.close);
  this->tick_(1000, 0.0f, RUNNING);
  EXPECT_NEAR(this->valve_.position, 0.71f, 0.01f);
  this->tick_silent_(1200);
  EXPECT_FALSE(relays.close);
}

// Without one reading only the loop can stop the motor
TEST_F(CurrentBasedValveTest, CommandFromARestoreCallbackWithSilentSensorsStops) {
  this->save_position_(0.0f);
  bool sent = false;
  this->valve_.add_on_state_callback([&]() {
    if (!sent) {
      sent = true;
      this->valve_.make_call().set_position(0.8f).perform();
    }
  });
  this->setup_();
  this->tick_silent_(2600);
  EXPECT_FALSE(relays.open);
}

// A command before setup() neither skips setup() nor the saving of the state
TEST_F(CurrentBasedValveTest, CommandBeforeSetupKeepsSetup) {
  this->stop_();
  this->command_(1.0f);
  EXPECT_TRUE(relays.open);
  this->setup_();
  EXPECT_TRUE(this->valve_.is_ready());
  // setup() registered the sensor callbacks: the end position is seen from the readings
  this->tick_(1000, RUNNING, 0.0f);
  this->tick_(1000, 0.0f, 0.0f);
  EXPECT_EQ(this->valve_.current_operation, VALVE_OPERATION_IDLE);
  EXPECT_EQ(this->valve_.position, VALVE_OPEN);
  EXPECT_FALSE(relays.open);
}

}  // namespace esphome::current_based::testing
