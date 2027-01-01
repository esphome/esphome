#include <gtest/gtest.h>

#include <cmath>
#include <string>

#include "esphome/components/current_based/valve/current_based_valve.h"
#include "esphome/core/application.h"
#include "esphome/core/automation.h"
#include "esphome/core/base_automation.h"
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
  delay(stop_blocks_ms);
}

// The state the actions saw
valve::ValveOperation seen_operation;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
float seen_position;                   // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

void see_state(TriggerTargetOp op) {
  if (op == TriggerTargetOp::TRIGGER_TARGET_OP_STOP)
    return;
  seen_operation = stop_valve->current_operation;
  seen_position = stop_valve->position;
}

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
    valve.actuator_.last_publish_time_ -= ms;
    valve.open_reading_time_ -= ms;
    valve.close_reading_time_ -= ms;
    if (valve.setup_stop_time_ != 0)
      valve.setup_stop_time_ -= ms;
  }
  static bool cancel_start(CurrentBasedValve &valve) {
    return valve.cancel_timeout(CurrentBasedValve::START_TIMEOUT_ID);
  }
  static void stop_high_freq(CurrentBasedValve &valve) { valve.high_freq_.stop(); }
};

// Application::setup() sets this bit once every component is set up
class AppSetupState : public Application {
 public:
  static void set_complete(bool complete) {
    uint8_t Application::*state = &AppSetupState::app_state_;
    if (complete) {
      App.*state |= APP_STATE_SETUP_COMPLETE;
    } else {
      App.*state &= ~APP_STATE_SETUP_COMPLETE;
    }
  }
};

static constexpr float RUNNING = 0.6f;
static constexpr float LOW = 0.4f;  // above the moving threshold of close, below the one of open
static constexpr float BLOCKED = 1.0f;
static constexpr uint32_t WAIT_MS = 300;

// Another valve with the same name shares the saved position; own sensors, as setup() registers callbacks
struct Twin {
  Twin() {
    this->valve.set_open_sensor(&this->open);
    this->valve.set_close_sensor(&this->close);
    this->valve.setup();
  }
  ~Twin() { ValveClockAccess::stop_high_freq(this->valve); }
  sensor::Sensor open;
  sensor::Sensor close;
  CurrentBasedValve valve;
};

class CurrentBasedValveTest : public ::testing::Test {
 protected:
  void SetUp() override {
    relays = {};
    stop_sends = StopSends::STOP_SENDS_NOTHING;
    stop_valve = &this->valve_;
    open_blocks_ms = 0;
    open_updates = nullptr;
    stop_blocks_ms = 0;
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

  // A valve that is gone must not have a timeout or the fast loop left
  void TearDown() override {
    ValveClockAccess::cancel_start(this->valve_);
    ValveClockAccess::stop_high_freq(this->valve_);
    AppSetupState::set_complete(false);
    App.set_loop_interval(16);
  }

  void record_actions_() {
    events.clear();
    this->valve_.set_open_action(TriggerTarget<>(record<'O'>));
    this->valve_.set_close_action(TriggerTarget<>(record<'C'>));
    this->valve_.set_stop_action(TriggerTarget<>(record<'S'>));
  }

  void set_clock_() { LoopBlockingGuard clock{nullptr, nullptr, millis()}; }

  // Runs setup(); afterwards call() runs the loop only while the valve has it enabled
  void restart_() {
    this->valve_.call();
    AppSetupState::set_complete(true);
    this->valve_.call();
  }

  // The same, and the first run since the restart has run the stop action; it is dropped before it moves
  void setup_() {
    this->restart_();
    ValveClockAccess::age(this->valve_, 1000);
    this->command_(this->valve_.position > 0.5f ? VALVE_CLOSED : VALVE_OPEN);
    run_scheduler(10);
    this->stop_();
    ValveClockAccess::age(this->valve_, 1000);
    relays = {};
    events.clear();
  }

  void save_position_(float position) {
    Twin twin;
    twin.valve.position = position;
    twin.valve.publish_state();
  }

  float saved_position_() { return Twin{}.valve.position; }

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

  // Sets up the valve and opens it for one second
  void open_for_1s_() {
    this->setup_();
    this->command_(1.0f);
    this->tick_(1000, RUNNING, 0.0f);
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
  this->tick_(1000, LOW, LOW);  // too low to be a malfunction of the open circuit
  EXPECT_EQ(this->valve_.current_operation, VALVE_OPERATION_CLOSING);
  this->stop_();
  this->tick_silent_(1000);
  this->command_(1.0f);
  this->tick_(1000, LOW, 0.0f);
  EXPECT_EQ(this->valve_.position, VALVE_OPEN);
}

TEST_F(CurrentBasedValveTest, StopEndsARun) {
  this->open_for_1s_();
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
  this->open_for_1s_();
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
  EXPECT_EQ(events, "-SO-OS");
  run_scheduler(WAIT_MS + 20);
  EXPECT_EQ(events, "-SO-OS-SC");
  this->stop_();
  EXPECT_EQ(events, "-SO-OS-SC-CS");
}

TEST_F(CurrentBasedValveTest, OppositeCommandAfterAStopWaits) {
  this->open_for_1s_();
  this->stop_();
  this->command_(0.0f);
  EXPECT_FALSE(relays.close);
  run_scheduler(WAIT_MS + 20);
  EXPECT_TRUE(relays.close);
}

TEST_F(CurrentBasedValveTest, ChangeOfDirectionWithoutWaitTime) {
  this->open_for_1s_();
  this->valve_.set_direction_change_wait_time(0);
  this->command_(0.0f);
  run_scheduler(0);
  EXPECT_EQ(relays.stops, 1);
  EXPECT_TRUE(relays.close);
  EXPECT_FALSE(relays.both_on);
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
  this->open_for_1s_();
  stop_blocks_ms = WAIT_MS + 20;
  this->command_(0.0f);
  run_scheduler(WAIT_MS / 2);
  EXPECT_FALSE(relays.close);
  run_scheduler(WAIT_MS);
  EXPECT_TRUE(relays.close);
}

// The stop action of a change of direction sends a command back to the old direction: only that one is driven
TEST_F(CurrentBasedValveTest, CommandFromTheStopActionReplacesTheChangeOfDirection) {
  this->open_for_1s_();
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
  this->open_for_1s_();
  stop_sends = StopSends::STOP_SENDS_POSITION;
  stop_position = 1.0f;
  stop_blocks_ms = 150;
  this->command_(0.0f);
  EXPECT_TRUE(relays.open);
  const float position = this->valve_.position;
  this->tick_silent_(0);
  EXPECT_GT(this->valve_.position - position, 0.012f);
}

TEST_F(CurrentBasedValveTest, SameCommandFromTheStopActionStillDrives) {
  this->open_for_1s_();
  stop_sends = StopSends::STOP_SENDS_POSITION;
  stop_position = 0.0f;
  this->command_(0.0f);
  run_scheduler(WAIT_MS + 20);
  EXPECT_EQ(this->valve_.current_operation, VALVE_OPERATION_CLOSING);
  EXPECT_TRUE(relays.close);
  EXPECT_FALSE(relays.both_on);
}

TEST_F(CurrentBasedValveTest, StopFromTheStopActionCancelsTheChangeOfDirection) {
  this->open_for_1s_();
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
  this->open_for_1s_();
  this->tick_(100, NAN, 0.0f);
  EXPECT_EQ(this->valve_.current_operation, VALVE_OPERATION_IDLE);
  EXPECT_FALSE(relays.open);
  EXPECT_NEAR(this->valve_.position, 0.61f, 0.01f);
}

TEST_F(CurrentBasedValveTest, SilentSensorStopsAfterSensorTimeout) {
  this->open_for_1s_();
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

TEST_F(CurrentBasedValveTest, MalfunctionActionRunsAfterTheStop) {
  this->record_actions_();
  this->valve_.set_on_malfunction([] { events += 'M'; });
  this->setup_();
  this->command_(1.0f);
  this->tick_(1000, RUNNING, RUNNING);
  EXPECT_EQ(events, "-SO-OSM");
  EXPECT_EQ(this->valve_.current_operation, VALVE_OPERATION_IDLE);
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

// on_boot with a high priority runs before setup(): nothing would see the end position or stop the motor yet
TEST_F(CurrentBasedValveTest, CommandBeforeSetupStartsAfterTheWholeSetup) {
  this->save_position_(0.81f);
  this->command_(0.6f);
  run_scheduler(20);
  EXPECT_FALSE(relays.open || relays.close);
  this->valve_.call();
  this->valve_.call();
  run_scheduler(WAIT_MS + 40);
  EXPECT_FALSE(relays.close);  // the other components are not set up yet
  AppSetupState::set_complete(true);
  this->valve_.call();
  run_scheduler(2 * WAIT_MS + 60);  // after the stop of the restart and after the one of the first run
  EXPECT_TRUE(relays.close);
  EXPECT_EQ(this->valve_.current_operation, VALVE_OPERATION_CLOSING);
  this->tick_(1000, 0.0f, RUNNING);
  EXPECT_NEAR(this->valve_.position, 0.71f, 0.01f);
  this->tick_(1200, 0.0f, RUNNING);
  EXPECT_FALSE(relays.close);
}

TEST_F(CurrentBasedValveTest, StopBeforeSetupCancelsTheCommand) {
  relays.open = true;
  this->command_(1.0f);
  this->stop_();
  this->restart_();
  EXPECT_FALSE(relays.open);  // the stop action has run
  run_scheduler(2 * WAIT_MS + 60);
  EXPECT_FALSE(relays.open);
}

// Another component can hold up the setup for long, for example while it waits for a connection
TEST_F(CurrentBasedValveTest, StopWorksWhileOtherComponentsAreSetUp) {
  this->valve_.call();
  relays.open = true;
  this->stop_();
  EXPECT_FALSE(relays.open);
}

// The relays come first, then the valve, then the components that may hold up the setup (DATA is the default)
TEST_F(CurrentBasedValveTest, SetupComesRightAfterTheSwitches) {
  EXPECT_LT(this->valve_.get_setup_priority(), setup_priority::HARDWARE - 2.0f);  // template switch
  EXPECT_GT(this->valve_.get_setup_priority(), setup_priority::DATA);
}

// A relay that restores its state must not stay on until that component is done
TEST_F(CurrentBasedValveTest, RelayIsSwitchedOffWhileOtherComponentsAreSetUp) {
  relays.open = true;
  this->valve_.call();
  this->valve_.call();
  EXPECT_FALSE(relays.open);
  this->valve_.call();
  EXPECT_EQ(relays.stops, 1);  // not in each loop
  // A relay that was set up after that, before another component holds up the setup
  relays.open = true;
  ValveClockAccess::age(this->valve_, 1000);
  this->valve_.call();
  EXPECT_FALSE(relays.open);
  EXPECT_EQ(relays.stops, 2);
  // The stop after the setup still comes, for a relay that was not set up yet
  relays.open = true;
  AppSetupState::set_complete(true);
  this->valve_.call();
  EXPECT_FALSE(relays.open);
  EXPECT_EQ(relays.stops, 3);
}

// A command from that stop action waits until the setup is done, and a stop does not call the action again
TEST_F(CurrentBasedValveTest, PositionFromTheStopActionDuringTheSetupWaits) {
  stop_sends = StopSends::STOP_SENDS_POSITION;
  stop_position = 1.0f;
  this->valve_.call();
  this->valve_.call();
  run_scheduler(WAIT_MS + 40);
  EXPECT_EQ(relays.stops, 1);
  EXPECT_FALSE(relays.open);
  AppSetupState::set_complete(true);
  this->valve_.call();
  run_scheduler(2 * WAIT_MS + 60);
  EXPECT_TRUE(relays.open);
}

TEST_F(CurrentBasedValveTest, StopFromTheStopActionDuringTheSetupDoesNotRepeatIt) {
  stop_sends = StopSends::STOP_SENDS_STOP;
  this->valve_.call();
  this->valve_.call();
  EXPECT_EQ(relays.stops, 1);
}

// With a raised loop_interval the loop would stop the motor late
TEST_F(CurrentBasedValveTest, LoopRunsContinuouslyOnlyWhileNeeded) {
  EXPECT_FALSE(HighFrequencyLoopRequester::is_high_frequency());
  this->valve_.call();
  EXPECT_TRUE(HighFrequencyLoopRequester::is_high_frequency());
  this->setup_();
  EXPECT_FALSE(HighFrequencyLoopRequester::is_high_frequency());
  this->command_(1.0f);
  EXPECT_FALSE(HighFrequencyLoopRequester::is_high_frequency());  // the default interval is fast enough
  this->stop_();
  App.set_loop_interval(1000);
  this->command_(1.0f);
  EXPECT_TRUE(HighFrequencyLoopRequester::is_high_frequency());
  this->tick_(1000, RUNNING, 0.0f);
  this->command_(0.0f);  // waits for direction_change_wait_time, which the scheduler ends
  EXPECT_FALSE(HighFrequencyLoopRequester::is_high_frequency());
  run_scheduler(WAIT_MS + 40);
  EXPECT_TRUE(relays.close);
  EXPECT_TRUE(HighFrequencyLoopRequester::is_high_frequency());
  this->tick_(1000, 0.0f, RUNNING);
  this->tick_(1000, 0.0f, 0.0f);
  EXPECT_EQ(this->valve_.current_operation, VALVE_OPERATION_IDLE);
  EXPECT_FALSE(HighFrequencyLoopRequester::is_high_frequency());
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
  this->restart_();
  run_scheduler(2 * WAIT_MS + 60);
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
  this->restart_();
  run_scheduler(2 * WAIT_MS + 60);
  EXPECT_TRUE(relays.open);
  this->tick_silent_(2600);
  EXPECT_FALSE(relays.open);
}

// A command before setup() neither skips setup() nor the saving of the state
TEST_F(CurrentBasedValveTest, CommandBeforeSetupKeepsSetup) {
  this->stop_();
  this->command_(1.0f);
  this->restart_();
  EXPECT_TRUE(this->valve_.is_ready());
  run_scheduler(2 * WAIT_MS + 60);
  EXPECT_TRUE(relays.open);
  // setup() registered the sensor callbacks: the end position is seen from the readings
  this->tick_(1000, RUNNING, 0.0f);
  this->tick_(1000, 0.0f, 0.0f);
  EXPECT_EQ(this->valve_.current_operation, VALVE_OPERATION_IDLE);
  EXPECT_EQ(this->valve_.position, VALVE_OPEN);
  EXPECT_FALSE(relays.open);
}

TEST_F(CurrentBasedValveTest, ActionsSeeTheNewState) {
  this->valve_.set_open_action(TriggerTarget<>(see_state));
  this->valve_.set_stop_action(TriggerTarget<>(see_state));
  this->setup_();
  this->command_(1.0f);
  EXPECT_EQ(seen_operation, VALVE_OPERATION_OPENING);
  this->tick_(1000, RUNNING, 0.0f);
  this->tick_(1000, 0.0f, 0.0f);
  EXPECT_EQ(seen_operation, VALVE_OPERATION_IDLE);
  EXPECT_EQ(seen_position, VALVE_OPEN);
}

// on_closed fires on every publish of the closed position, so a stop in it must not publish again
TEST_F(CurrentBasedValveTest, StopFromOnClosedDoesNotRepeat) {
  this->open_for_1s_();
  int closed = 0;
  this->valve_.add_on_state_callback([&]() {
    if (this->valve_.position == VALVE_CLOSED && ++closed < 10)
      this->valve_.make_call().set_stop(true).perform();
  });
  this->stop_();
  this->tick_silent_(1000);
  this->command_(0.0f);
  this->tick_(1000, 0.0f, RUNNING);
  this->tick_(1000, 0.0f, 0.0f);
  EXPECT_EQ(closed, 1);
}

// The stop action after a restart sends a command: it waits as well
TEST_F(CurrentBasedValveTest, CommandFromTheFirstStopActionWaits) {
  stop_sends = StopSends::STOP_SENDS_POSITION;
  stop_position = 1.0f;
  this->restart_();
  run_scheduler(WAIT_MS + WAIT_MS / 2);
  EXPECT_EQ(relays.stops, 2);
  EXPECT_FALSE(relays.open);
  run_scheduler(WAIT_MS);
  EXPECT_TRUE(relays.open);
}

// The same long after the restart
TEST_F(CurrentBasedValveTest, CommandFromTheStopActionOfAStopCommandWaits) {
  this->restart_();
  ValveClockAccess::age(this->valve_, 1000);
  stop_sends = StopSends::STOP_SENDS_POSITION;
  stop_position = 1.0f;
  this->stop_();
  // The first run since the restart runs the stop action once more and waits again
  run_scheduler(WAIT_MS + WAIT_MS / 2);
  EXPECT_FALSE(relays.open || relays.close);
  EXPECT_EQ(relays.stops, 3);  // restart, command, first run
  run_scheduler(WAIT_MS);
  EXPECT_TRUE(relays.open);
}

TEST_F(CurrentBasedValveTest, CommandFromTheStopActionBeforeTheFirstRunWaits) {
  this->restart_();
  ValveClockAccess::age(this->valve_, 1000);
  stop_sends = StopSends::STOP_SENDS_POSITION;
  stop_position = 1.0f;
  this->command_(0.0f);
  run_scheduler(WAIT_MS / 2);
  EXPECT_FALSE(relays.open || relays.close);
  run_scheduler(WAIT_MS);
  EXPECT_TRUE(relays.open);
}

TEST_F(CurrentBasedValveTest, SavedNanIsNotPublished) {
  this->save_position_(NAN);
  float published = -1.0f;
  this->valve_.add_on_state_callback([&]() { published = this->valve_.position; });
  this->setup_();
  EXPECT_EQ(published, 0.5f);
}

// A relay may still be on after a restart of the device alone, for example one switched by radio
TEST_F(CurrentBasedValveTest, FirstRunAfterARestartStopsFirst) {
  relays.open = true;
  this->restart_();
  EXPECT_FALSE(relays.open);  // also without a command
  // That stop did not reach the relay, as its connection was not up yet
  relays.open = true;
  ValveClockAccess::age(this->valve_, 1000);
  this->command_(0.0f);
  run_scheduler(20);
  EXPECT_FALSE(relays.open);
  run_scheduler(WAIT_MS / 2);
  EXPECT_FALSE(relays.open || relays.close);
  run_scheduler(WAIT_MS);
  EXPECT_TRUE(relays.close);
  EXPECT_FALSE(relays.both_on);
  EXPECT_EQ(relays.stops, 2);
}

TEST_F(CurrentBasedValveTest, StopAtStandstillRunsTheStopAction) {
  this->setup_();
  relays.open = true;  // as after a restart with a relay that restores its state
  this->stop_();
  EXPECT_FALSE(relays.open);
  EXPECT_EQ(relays.stops, 1);
  // A stop action that sends a stop does not call itself
  stop_sends = StopSends::STOP_SENDS_STOP;
  this->stop_();
  EXPECT_EQ(relays.stops, 2);
}

TEST_F(CurrentBasedValveTest, MotorRunsUntilABlockingStopActionIsDone) {
  this->open_for_1s_();
  stop_blocks_ms = 300;
  this->stop_();
  EXPECT_NEAR(this->valve_.position, 0.63f, 0.01f);
}

// The run time says "at the target" at the reading of the open circuit, just before the close circuit shows its current
TEST_F(CurrentBasedValveTest, ReadingAtTheTargetDoesNotHideAMalfunction) {
  this->valve_.set_on_malfunction([] { events += 'M'; });
  this->setup_();
  this->command_(0.6f);
  this->tick_(1200, RUNNING, RUNNING);
  EXPECT_EQ(events, "M");
}

// The sensors publish one after the other: the open circuit reads zero before the close circuit shows its current
TEST_F(CurrentBasedValveTest, EndReadingDoesNotHideAMalfunction) {
  this->valve_.set_on_malfunction([] { events += 'M'; });
  this->setup_();
  this->command_(1.0f);
  this->tick_(1000, 0.0f, RUNNING);
  EXPECT_EQ(events, "M");
  EXPECT_NE(this->valve_.position, VALVE_OPEN);
}

static Automation<> *stop_automation;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

// valve.stop after a delay comes when the trigger of the stop action has returned. If it ran the action again, that
// would go on endlessly and no run could start, as each stop drops the waiting one.
TEST_F(CurrentBasedValveTest, DelayedStopFromTheStopActionDoesNotRepeatIt) {
  int runs = 0;
  bool reachable = false;
  LambdaAction<> count([&runs, &reachable]() {
    runs++;
    if (reachable)
      relays = {};
  });
  DelayAction<> wait;
  wait.set_delay([]() -> uint32_t { return 20; });
  LambdaAction<> stop([this]() { this->valve_.make_call().set_stop(true).perform(); });
  Automation<> automation;
  automation.add_actions({&count, &wait, &stop});
  stop_automation = &automation;
  this->valve_.set_stop_action(TriggerTarget<>(trigger_target_automation<&stop_automation>));

  // A relay that is still on and cannot be reached yet
  relays.close = true;
  this->restart_();
  run_scheduler(200);
  EXPECT_EQ(runs, 1);
  // The stop that was left out has not switched it off, so the first run needs the stop action
  reachable = true;
  this->command_(0.6f);
  run_scheduler(WAIT_MS + 100);
  EXPECT_EQ(runs, 2);
  EXPECT_FALSE(relays.close || relays.both_on);
  // Its valve.stop has dropped that run
  this->command_(0.6f);
  run_scheduler(WAIT_MS + 100);
  EXPECT_TRUE(relays.open);
  this->stop_();
  run_scheduler(200);
  EXPECT_EQ(runs, 3);
  automation.stop();
}

}  // namespace esphome::current_based::testing
