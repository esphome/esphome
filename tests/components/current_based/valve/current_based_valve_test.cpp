#include <gtest/gtest.h>

#include <cmath>

#include "esphome/components/current_based/valve/current_based_valve.h"
#include "esphome/core/application.h"
#include "esphome/core/automation.h"

namespace esphome::current_based::testing {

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

Relays relays;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
// A command the next stop action sends once, as an automation on the stop action might
float stop_sends_position = NAN;          // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
CurrentBasedValve *stop_valve = nullptr;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

void relay_open(TriggerTargetOp op) {
  if (op == TriggerTargetOp::TRIGGER_TARGET_OP_STOP)
    return;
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
  if (!std::isnan(stop_sends_position) && stop_valve != nullptr) {
    const float position = stop_sends_position;
    stop_sends_position = NAN;
    stop_valve->make_call().set_position(position).perform();
  }
}

void malfunction() { relays.malfunctions++; }

}  // namespace

static constexpr float RUNNING = 0.6f;

// The valve takes every time from the loop clock, so these tests set it: commands, readings and loops happen at now_
class CurrentBasedValveTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->valve_.set_open_sensor(&this->open_sensor_);
    this->valve_.set_close_sensor(&this->close_sensor_);
    this->valve_.set_open_moving_current_threshold(0.5f);
    this->valve_.set_close_moving_current_threshold(0.5f);
    this->valve_.set_open_duration(10000);
    this->valve_.set_close_duration(10000);
    this->valve_.set_max_duration(15000);
    this->valve_.set_start_sensing_delay(500);
    this->valve_.set_sensor_timeout(2000);
    relays = {};
    stop_sends_position = NAN;
    stop_valve = &this->valve_;
    this->valve_.set_open_action(TriggerTarget<>(relay_open));
    this->valve_.set_close_action(TriggerTarget<>(relay_close));
    this->valve_.set_stop_action(TriggerTarget<>(relay_stop));
    this->valve_.set_on_malfunction(malfunction);
    this->set_clock_();
    this->valve_.setup();
    this->valve_.position = 0.5f;
    this->valve_.make_call().set_position(0.5f).perform();  // sets the actuator's position, no run
  }

  void set_clock_() { LoopBlockingGuard clock{nullptr, nullptr, this->now_}; }

  // Moves the loop clock on, publishes both readings at the new time and runs one loop of the valve
  void tick_(uint32_t ms, float open, float close) {
    this->now_ += ms;
    this->set_clock_();
    this->open_sensor_.publish_state(open);
    this->close_sensor_.publish_state(close);
    this->valve_.loop();
  }

  // Moves the loop clock on without a reading, as with a sensor that stopped reporting
  void tick_silent_(uint32_t ms) {
    this->now_ += ms;
    this->set_clock_();
    this->valve_.loop();
  }

  void command_(float position) {
    this->set_clock_();
    this->valve_.make_call().set_position(position).perform();
  }

  CurrentBasedValve valve_;
  sensor::Sensor open_sensor_;
  sensor::Sensor close_sensor_;
  uint32_t now_{1000};
};

TEST_F(CurrentBasedValveTest, EndIsReachedWhenTheCurrentDrops) {
  this->command_(1.0f);
  EXPECT_TRUE(relays.open);
  this->tick_(1000, RUNNING, 0.0f);
  EXPECT_EQ(this->valve_.current_operation, VALVE_OPERATION_OPENING);
  this->tick_(1000, 0.0f, 0.0f);
  EXPECT_EQ(this->valve_.current_operation, VALVE_OPERATION_IDLE);
  EXPECT_EQ(this->valve_.position, valve::VALVE_OPEN);
  EXPECT_FALSE(relays.open);
}

// A change of direction goes through the stop action, so both relays are never on at once
TEST_F(CurrentBasedValveTest, ReversingRunsTheStopActionFirst) {
  this->command_(1.0f);
  this->tick_(1000, RUNNING, 0.0f);
  this->command_(0.0f);
  EXPECT_EQ(this->valve_.current_operation, VALVE_OPERATION_CLOSING);
  EXPECT_EQ(relays.stops, 1);
  EXPECT_TRUE(relays.close);
  EXPECT_FALSE(relays.both_on);
}

// The stop action of a change of direction sends a command back to the old direction: only that one is driven
TEST_F(CurrentBasedValveTest, CommandFromTheStopActionOfAReversalDrivesOneDirection) {
  this->command_(1.0f);
  this->tick_(1000, RUNNING, 0.0f);
  stop_sends_position = 1.0f;
  this->command_(0.0f);
  EXPECT_EQ(this->valve_.current_operation, VALVE_OPERATION_OPENING);
  EXPECT_TRUE(relays.open);
  EXPECT_FALSE(relays.close);
  EXPECT_FALSE(relays.both_on);
}

TEST_F(CurrentBasedValveTest, StartOfARunIsPublishedAtOnce) {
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
  this->set_clock_();
  this->open_sensor_.publish_state(0.0f);
  this->close_sensor_.publish_state(0.0f);
  this->command_(1.0f);
  this->tick_silent_(1000);
  EXPECT_EQ(this->valve_.current_operation, VALVE_OPERATION_OPENING);
  EXPECT_TRUE(relays.open);
}

TEST_F(CurrentBasedValveTest, MissingReadingStopsWithoutReachingTheEnd) {
  this->command_(1.0f);
  this->tick_(1000, RUNNING, 0.0f);
  this->tick_(100, NAN, 0.0f);
  EXPECT_EQ(this->valve_.current_operation, VALVE_OPERATION_IDLE);
  EXPECT_FALSE(relays.open);
  EXPECT_NEAR(this->valve_.position, 0.61f, 0.01f);
}

TEST_F(CurrentBasedValveTest, SilentSensorStopsAfterSensorTimeout) {
  this->command_(1.0f);
  this->tick_(1000, RUNNING, 0.0f);
  this->tick_silent_(1900);
  EXPECT_EQ(this->valve_.current_operation, VALVE_OPERATION_OPENING);
  this->tick_silent_(200);
  EXPECT_EQ(this->valve_.current_operation, VALVE_OPERATION_IDLE);
  EXPECT_FALSE(relays.open);
}

// The stop action of a change of direction sends the new target again: the new direction is still driven
TEST_F(CurrentBasedValveTest, SameCommandFromTheStopActionOfAReversalStillDrives) {
  this->command_(1.0f);
  this->tick_(1000, RUNNING, 0.0f);
  stop_sends_position = 0.0f;
  this->command_(0.0f);
  EXPECT_EQ(this->valve_.current_operation, VALVE_OPERATION_CLOSING);
  EXPECT_TRUE(relays.close);
  EXPECT_FALSE(relays.open);
  EXPECT_FALSE(relays.both_on);
}

// on_closed fires on every publish at the closed position, so leaving it publishes only once the estimate moved
TEST_F(CurrentBasedValveTest, LeavingAnEndPositionIsNotPublishedAsThatEnd) {
  this->command_(0.0f);
  this->tick_(1000, 0.0f, RUNNING);
  this->tick_(1000, 0.0f, 0.0f);
  ASSERT_EQ(this->valve_.position, valve::VALVE_CLOSED);
  int published_closed = 0;
  this->valve_.add_on_state_callback([&]() {
    if (this->valve_.position == valve::VALVE_CLOSED)
      published_closed++;
  });
  this->command_(0.5f);
  EXPECT_TRUE(relays.open);
  this->tick_(1000, RUNNING, 0.0f);
  EXPECT_EQ(published_closed, 0);
  EXPECT_GT(this->valve_.position, valve::VALVE_CLOSED);
}

TEST_F(CurrentBasedValveTest, CurrentInTheOtherCircuitIsAMalfunction) {
  this->command_(1.0f);
  this->tick_(1000, RUNNING, RUNNING);
  EXPECT_EQ(relays.malfunctions, 1);
  EXPECT_EQ(this->valve_.current_operation, VALVE_OPERATION_IDLE);
  EXPECT_FALSE(relays.open);
}

// The rollback timeout runs on the scheduler, which on the host build reads the real time, so the test waits for it
TEST_F(CurrentBasedValveTest, ObstacleRollsBackAndACommandCancelsTheRollback) {
  this->valve_.set_open_obstacle_current_threshold(0.8f);
  this->valve_.set_obstacle_rollback(0.1f);
  this->command_(1.0f);
  this->tick_(1000, 1.0f, 0.0f);
  EXPECT_EQ(this->valve_.current_operation, VALVE_OPERATION_IDLE);
  EXPECT_FALSE(relays.open);
  // A command cancels the pending rollback
  this->command_(0.55f);
  EXPECT_FALSE(App.scheduler.cancel_timeout(&this->valve_, static_cast<uint32_t>(0)));
  this->valve_.make_call().set_stop(true).perform();

  // Without a command the valve moves back after the rollback delay
  this->command_(1.0f);
  this->tick_(1000, 1.0f, 0.0f);
  ASSERT_FALSE(relays.open);
  const uint32_t start = millis();
  while (millis() - start < 500) {
    App.scheduler.call(millis());
    delay(5);
  }
  EXPECT_EQ(this->valve_.current_operation, VALVE_OPERATION_CLOSING);
  EXPECT_TRUE(relays.close);
  this->valve_.make_call().set_stop(true).perform();
}

// A command before setup() (on_boot with a high priority) neither skips setup() nor the saving of the state
TEST(CurrentBasedValveSetupTest, CommandBeforeSetupKeepsSetup) {
  relays = {};
  stop_valve = nullptr;
  uint32_t now = 1000;
  LoopBlockingGuard clock0{nullptr, nullptr, now};
  sensor::Sensor open_sensor;
  sensor::Sensor close_sensor;
  CurrentBasedValve valve;
  valve.set_open_sensor(&open_sensor);
  valve.set_close_sensor(&close_sensor);
  valve.set_open_moving_current_threshold(0.5f);
  valve.set_close_moving_current_threshold(0.5f);
  valve.set_open_duration(10000);
  valve.set_close_duration(10000);
  valve.set_max_duration(15000);
  valve.set_start_sensing_delay(500);
  valve.set_sensor_timeout(2000);
  valve.set_open_action(TriggerTarget<>(relay_open));
  valve.set_close_action(TriggerTarget<>(relay_close));
  valve.set_stop_action(TriggerTarget<>(relay_stop));
  // valve.stop and then a position, as an on_boot automation might send them
  valve.make_call().set_stop(true).perform();
  valve.make_call().set_position(1.0f).perform();
  EXPECT_TRUE(relays.open);
  valve.call();  // runs setup()
  EXPECT_TRUE(valve.is_ready());
  // setup() registered the sensor callbacks: the end position is seen from the readings
  now += 1000;
  LoopBlockingGuard clock1{nullptr, nullptr, now};
  open_sensor.publish_state(RUNNING);
  close_sensor.publish_state(0.0f);
  now += 1000;
  LoopBlockingGuard clock2{nullptr, nullptr, now};
  open_sensor.publish_state(0.0f);
  close_sensor.publish_state(0.0f);
  EXPECT_EQ(valve.current_operation, VALVE_OPERATION_IDLE);
  EXPECT_EQ(valve.position, valve::VALVE_OPEN);
  EXPECT_FALSE(relays.open);
}

}  // namespace esphome::current_based::testing
