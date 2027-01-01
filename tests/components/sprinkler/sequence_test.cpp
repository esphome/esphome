#include <gtest/gtest.h>

#include <array>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "esphome/components/sprinkler/sprinkler.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"

namespace esphome::sprinkler::testing {

struct Event {
  uint32_t at_ms;
  std::string what;
};

// Records every change of state with the time it happened
class RecordingSwitch : public switch_::Switch {
 public:
  void init(const char *name, std::vector<Event> *events, const uint32_t *start) {
    this->name_ = name;
    this->events_ = events;
    this->start_ = start;
  }

 protected:
  void write_state(bool state) override {
    if (state != this->state) {
      this->events_->push_back({millis() - *this->start_, std::string(this->name_) + (state ? " on" : " off")});
    }
    this->publish_state(state);
  }

  const char *name_{""};
  std::vector<Event> *events_{nullptr};
  const uint32_t *start_{nullptr};
};

static constexpr uint32_t RUN = 10;  // seconds
static constexpr uint32_t TOLERANCE_MS = 150;
static constexpr int NO_PUMP = -1;

class SprinklerSequenceTest : public ::testing::Test {
 protected:
  /// Builds a controller with one valve per entry; each entry is the index of the valve's pump, or NO_PUMP
  void build(std::initializer_list<int> pumps) {
    this->controller_ = std::make_unique<Sprinkler>("test", std::span(this->valves_).first(pumps.size()));
    this->controller_->set_controller_auto_adv_switch(&this->auto_advance_sw_);
    this->controller_->set_controller_reverse_switch(&this->reverse_sw_);
    size_t i = 0;
    for (int pump : pumps) {
      this->controller_->add_valve(&this->controller_sw_[i]);
      this->controller_->configure_valve_switch(i, &this->valve_sw_[i], RUN);
      if (pump != NO_PUMP) {
        this->controller_->configure_valve_pump_switch(i, &this->pump_sw_[pump]);
      }
      i++;
    }
  }

  /// Adds a second controller with one valve ("w0") on the first pump
  void add_other_controller() {
    this->other_controller_ = std::make_unique<Sprinkler>("other", this->other_valves_);
    this->other_controller_->add_valve(&this->other_controller_sw_);
    this->other_controller_->configure_valve_switch(0, &this->other_valve_sw_, RUN);
    this->other_controller_->configure_valve_pump_switch(0, &this->pump_sw_[0]);
    this->controller_->add_controller(this->other_controller_.get());
    this->other_controller_->add_controller(this->controller_.get());
  }

  void SetUp() override {
    static constexpr const char *const VALVE_NAMES[] = {"v0", "v1", "v2"};
    static constexpr const char *const PUMP_NAMES[] = {"p0", "p1"};
    for (size_t i = 0; i < this->valve_sw_.size(); i++) {
      this->valve_sw_[i].init(VALVE_NAMES[i], &this->events_, &this->start_);
    }
    for (size_t i = 0; i < this->pump_sw_.size(); i++) {
      this->pump_sw_[i].init(PUMP_NAMES[i], &this->events_, &this->start_);
    }
    this->other_valve_sw_.init("w0", &this->events_, &this->start_);
    this->start_ = millis();
  }

  // Leave no timer behind that points at this fixture
  void TearDown() override {
    this->controller_->shutdown(true);
    if (this->other_controller_) {
      this->other_controller_->shutdown(true);
    }
    this->advance(30000);
  }

  /// Moves the clock on to `ms` after the start of the test, running the scheduler as the main loop would
  void advance_to(uint32_t ms) {
    while (millis() - this->start_ < ms) {
      delay(10);
      App.scheduler.call(millis());
    }
  }

  void advance(uint32_t ms) { this->advance_to(millis() - this->start_ + ms); }

  /// Checks the changes of state since the last check, in order, and when each one happened
  void expect_events(const std::vector<Event> &expected) {
    std::ostringstream text;
    for (const auto &event : this->events_) {
      text << event.at_ms << " " << event.what << "; ";
    }
    const std::string got = text.str();
    ASSERT_EQ(this->events_.size(), expected.size()) << got;
    for (size_t i = 0; i < expected.size(); i++) {
      EXPECT_EQ(this->events_[i].what, expected[i].what) << got;
      EXPECT_NEAR(this->events_[i].at_ms, expected[i].at_ms, TOLERANCE_MS) << this->events_[i].what << " in: " << got;
    }
    this->events_.clear();
  }

  std::vector<Event> events_;
  uint32_t start_{0};
  std::array<SprinklerValve, 3> valves_{};
  std::array<SprinklerValve, 1> other_valves_{};
  std::array<SprinklerControllerSwitch, 3> controller_sw_{};
  SprinklerControllerSwitch other_controller_sw_;
  SprinklerControllerSwitch auto_advance_sw_;
  SprinklerControllerSwitch reverse_sw_;
  std::array<RecordingSwitch, 3> valve_sw_{};
  std::array<RecordingSwitch, 2> pump_sw_{};
  RecordingSwitch other_valve_sw_;
  std::unique_ptr<Sprinkler> controller_;
  std::unique_ptr<Sprinkler> other_controller_;
};

TEST_F(SprinklerSequenceTest, FullCycleRunsEachValveForItsDuration) {
  this->build({NO_PUMP, NO_PUMP, NO_PUMP});
  this->controller_->start_full_cycle();
  EXPECT_EQ(this->controller_->controller_state(), ACTIVE);
  EXPECT_EQ(this->controller_->active_valve(), optional<size_t>(0));
  this->advance_to(4500);
  EXPECT_EQ(this->controller_->time_remaining_active_valve(), optional<uint32_t>(5));

  this->advance_to(31000);
  this->expect_events(
      {{0, "v0 on"}, {10000, "v0 off"}, {10000, "v1 on"}, {20000, "v1 off"}, {20000, "v2 on"}, {30000, "v2 off"}});
  EXPECT_EQ(this->controller_->controller_state(), IDLE);
  EXPECT_FALSE(this->controller_->active_valve().has_value());
}

// The pump must not drop out between valves that share it
TEST_F(SprinklerSequenceTest, SharedPumpStaysOnBetweenValves) {
  this->build({0, 0, 0});
  this->controller_->set_pump_start_delay(3);
  this->controller_->set_valve_stop_delay(2);
  this->controller_->start_full_cycle();
  EXPECT_EQ(this->controller_->controller_state(), STARTING);

  this->advance_to(36000);
  this->expect_events({{0, "v0 on"},
                       {3000, "p0 on"},
                       {13000, "v1 on"},
                       {13000, "v0 off"},
                       {23000, "v2 on"},
                       {23000, "v1 off"},
                       {33000, "p0 off"},
                       {35000, "v2 off"}});
}

TEST_F(SprinklerSequenceTest, OverlapOpensNextValveEarly) {
  this->build({NO_PUMP, NO_PUMP, NO_PUMP});
  this->controller_->set_valve_overlap(4);
  this->controller_->start_full_cycle();

  this->advance_to(23000);
  this->expect_events(
      {{0, "v0 on"}, {6000, "v1 on"}, {10000, "v0 off"}, {12000, "v2 on"}, {16000, "v1 off"}, {22000, "v2 off"}});
}

// Before the rewrite this configuration ended the cycle after the second valve
TEST_F(SprinklerSequenceTest, OverlapWithPumpDelaysRunsEveryValve) {
  this->build({0, 0, 0});
  this->controller_->set_valve_overlap(3);
  this->controller_->set_pump_start_delay(2);
  this->controller_->set_valve_stop_delay(2);
  this->controller_->start_full_cycle();

  this->advance_to(29000);
  this->expect_events({{0, "v0 on"},
                       {2000, "p0 on"},
                       {9000, "v1 on"},
                       {12000, "v0 off"},
                       {16000, "v2 on"},
                       {19000, "v1 off"},
                       {26000, "p0 off"},
                       {28000, "v2 off"}});
}

TEST_F(SprinklerSequenceTest, PumpOffDuringOpenDelaySwitchesWithTheValves) {
  this->build({0, 0});
  this->controller_->set_valve_open_delay(3);
  this->controller_->set_pump_switch_off_during_valve_open_delay(true);
  this->controller_->set_pump_start_delay(2);
  this->controller_->set_valve_stop_delay(2);
  this->controller_->start_full_cycle();

  this->advance_to(30000);
  // The pump delays apply to the first start and the last stop only
  this->expect_events({{0, "v0 on"},
                       {2000, "p0 on"},
                       {12000, "v0 off"},
                       {12000, "p0 off"},
                       {15000, "v1 on"},
                       {15000, "p0 on"},
                       {25000, "p0 off"},
                       {27000, "v1 off"}});
}

TEST_F(SprinklerSequenceTest, OpenDelayKeepsPumpOnAcrossTheGap) {
  this->build({0, 0});
  this->controller_->set_valve_open_delay(3);
  this->controller_->set_valve_start_delay(2);
  this->controller_->start_full_cycle();

  this->advance_to(8000);
  // Until v0's water stops it is the active valve
  EXPECT_EQ(this->controller_->active_valve(), optional<size_t>(0));
  this->advance_to(13500);
  EXPECT_EQ(this->controller_->active_valve(), optional<size_t>(1));
  EXPECT_EQ(this->controller_->controller_state(), STARTING);
  this->advance_to(26000);
  this->expect_events(
      {{0, "p0 on"}, {2000, "v0 on"}, {12000, "v0 off"}, {15000, "v1 on"}, {25000, "v1 off"}, {25000, "p0 off"}});
}

TEST_F(SprinklerSequenceTest, DifferentPumpsOverlap) {
  this->build({0, 1});
  this->controller_->set_valve_overlap(4);
  this->controller_->set_valve_start_delay(2);
  this->controller_->set_pump_stop_delay(1);
  this->controller_->start_full_cycle();

  this->advance_to(30000);
  // v0 flows 2 s to 12 s; v1's pump starts 2 s ahead so that v1 flows from 8 s
  this->expect_events({{0, "p0 on"},
                       {2000, "v0 on"},
                       {6000, "p1 on"},
                       {8000, "v1 on"},
                       {12000, "v0 off"},
                       {13000, "p0 off"},
                       {18000, "v1 off"},
                       {19000, "p1 off"}});
}

// A run as short as the pump start delay must not end the cycle early (issue 16291)
TEST_F(SprinklerSequenceTest, RunAsShortAsStartDelayStillRunsEveryValve) {
  this->build({0, 0, 0});
  this->controller_->set_valve_start_delay(5);
  for (size_t i = 0; i < 3; i++) {
    this->controller_->set_valve_run_duration(i, 5);
  }
  this->controller_->start_full_cycle();

  this->advance_to(21000);
  this->expect_events({{0, "p0 on"},
                       {5000, "v0 on"},
                       {10000, "v1 on"},
                       {10000, "v0 off"},
                       {15000, "v2 on"},
                       {15000, "v1 off"},
                       {20000, "v2 off"},
                       {20000, "p0 off"}});
}

// Two quick skips with a stop delay used to leave the last valve closed while its run was timed
TEST_F(SprinklerSequenceTest, QuickSkipsStillOpenTheSelectedValve) {
  this->build({0, 0, 0});
  this->controller_->set_pump_stop_delay(2);
  this->controller_->start_single_valve(0);
  this->advance_to(1000);
  this->controller_->next_valve();
  this->controller_->next_valve();
  EXPECT_EQ(this->controller_->active_valve(), optional<size_t>(2));
  EXPECT_TRUE(this->valve_sw_[2].state);

  this->advance_to(14000);
  this->expect_events({{0, "v0 on"},
                       {0, "p0 on"},
                       {1000, "v1 on"},
                       {1000, "v0 off"},
                       {1000, "v2 on"},
                       {1000, "v1 off"},
                       {11000, "v2 off"},
                       {13000, "p0 off"}});
}

TEST_F(SprinklerSequenceTest, SkipDuringStartFinishesTheStartFirst) {
  this->build({0, 0, 0});
  this->controller_->set_valve_start_delay(3);
  this->controller_->start_single_valve(0);
  this->advance_to(1000);
  this->controller_->next_valve();
  this->expect_events({{0, "p0 on"}});

  this->advance_to(14000);
  // The pump was started for v0, so v0 opens before the controller moves on
  this->expect_events({{3000, "v0 on"}, {3000, "v1 on"}, {3000, "v0 off"}, {13000, "v1 off"}, {13000, "p0 off"}});
}

TEST_F(SprinklerSequenceTest, LatestRequestDuringStartWins) {
  this->build({0, 0, 0});
  this->controller_->set_valve_start_delay(3);
  this->controller_->start_single_valve(0);
  this->advance_to(1000);
  this->controller_->next_valve();
  this->controller_->next_valve();
  this->controller_->shutdown();

  this->advance_to(5000);
  this->expect_events({{0, "p0 on"}, {3000, "v0 on"}, {3000, "v0 off"}, {3000, "p0 off"}});
  EXPECT_EQ(this->controller_->controller_state(), IDLE);
}

TEST_F(SprinklerSequenceTest, UserSwitchUsesTheConfiguredOverlap) {
  this->build({NO_PUMP, NO_PUMP});
  this->controller_->set_valve_overlap(4);
  this->controller_->start_single_valve(0);
  this->advance_to(2000);
  this->controller_->start_single_valve(1);

  this->advance_to(13000);
  this->expect_events({{0, "v0 on"}, {2000, "v1 on"}, {6000, "v0 off"}, {12000, "v1 off"}});
}

TEST_F(SprinklerSequenceTest, PauseAndResumeRunTheRemainingTime) {
  this->build({NO_PUMP, NO_PUMP});
  // The rest of a paused run is not lengthened to the minimum
  this->controller_->set_valve_minimum_run_duration(8);
  this->controller_->start_single_valve(0);
  this->advance_to(4000);
  this->controller_->pause();
  EXPECT_EQ(this->controller_->paused_valve(), optional<size_t>(0));
  this->advance_to(9000);
  this->controller_->resume();

  this->advance_to(16000);
  // Whole seconds are kept, so the 5.9 s left at the pause resume as 5 s
  this->expect_events({{0, "v0 on"}, {4000, "v0 off"}, {9000, "v0 on"}, {14000, "v0 off"}});
}

TEST_F(SprinklerSequenceTest, QueuedValveRunsBeforeTheRestOfTheCycle) {
  this->build({NO_PUMP, NO_PUMP, NO_PUMP});
  this->controller_->start_full_cycle();
  this->advance_to(1000);
  this->controller_->queue_valve(2, 5);

  this->advance_to(36000);
  this->expect_events({{0, "v0 on"},
                       {10000, "v0 off"},
                       {10000, "v2 on"},
                       {15000, "v2 off"},
                       {15000, "v1 on"},
                       {25000, "v1 off"},
                       {25000, "v2 on"},
                       {35000, "v2 off"}});
}

TEST_F(SprinklerSequenceTest, RepeatRunsTheCycleAgain) {
  this->build({NO_PUMP, NO_PUMP});
  this->controller_->set_repeat(1);
  this->controller_->start_full_cycle();

  this->advance_to(41000);
  this->expect_events({{0, "v0 on"},
                       {10000, "v0 off"},
                       {10000, "v1 on"},
                       {20000, "v1 off"},
                       {20000, "v0 on"},
                       {30000, "v0 off"},
                       {30000, "v1 on"},
                       {40000, "v1 off"}});
  EXPECT_EQ(this->controller_->controller_state(), IDLE);
}

TEST_F(SprinklerSequenceTest, ReverseRunsLastValveFirst) {
  this->build({NO_PUMP, NO_PUMP, NO_PUMP});
  this->controller_->set_reverse(true);
  this->controller_->start_full_cycle();

  this->advance_to(31000);
  this->expect_events(
      {{0, "v2 on"}, {10000, "v2 off"}, {10000, "v1 on"}, {20000, "v1 off"}, {20000, "v0 on"}, {30000, "v0 off"}});
}

TEST_F(SprinklerSequenceTest, PumpSharedWithAnotherControllerStaysOnUntilBothAreDone) {
  this->build({0});
  this->controller_->set_valve_stop_delay(2);
  this->add_other_controller();

  this->controller_->start_single_valve(0);
  this->advance_to(5000);
  this->other_controller_->start_single_valve(0);

  this->advance_to(16000);
  // The pump keeps running for the other controller, so v0 closes at once instead of 2 s after the pump
  this->expect_events(
      {{0, "v0 on"}, {0, "p0 on"}, {5000, "w0 on"}, {10000, "v0 off"}, {15000, "w0 off"}, {15000, "p0 off"}});
}

TEST_F(SprinklerSequenceTest, PumpSharedWithAnotherControllerThatStopsFirst) {
  this->build({0});
  this->controller_->set_valve_stop_delay(2);
  this->add_other_controller();

  this->controller_->start_single_valve(0);
  this->advance_to(3000);
  this->other_controller_->start_single_valve(0, 4);

  this->advance_to(13000);
  this->expect_events(
      {{0, "v0 on"}, {0, "p0 on"}, {3000, "w0 on"}, {7000, "w0 off"}, {10000, "p0 off"}, {12000, "v0 off"}});
}

TEST_F(SprinklerSequenceTest, PumpSharedWithAnotherControllerDuringOverlap) {
  this->build({0, 0});
  this->controller_->set_valve_overlap(3);
  this->add_other_controller();

  this->controller_->start_full_cycle();
  this->advance_to(5000);
  this->other_controller_->start_single_valve(0, 20);

  this->advance_to(26000);
  this->expect_events({{0, "v0 on"},
                       {0, "p0 on"},
                       {5000, "w0 on"},
                       {7000, "v1 on"},
                       {10000, "v0 off"},
                       {17000, "v1 off"},
                       {25000, "w0 off"},
                       {25000, "p0 off"}});
}

// The other controller still needs the pump, so it is not switched off for the open delay
TEST_F(SprinklerSequenceTest, PumpSharedWithAnotherControllerStaysOnDuringOpenDelay) {
  this->build({0, 0});
  this->controller_->set_valve_open_delay(3);
  this->controller_->set_pump_switch_off_during_valve_open_delay(true);
  this->add_other_controller();

  this->controller_->start_full_cycle();
  this->advance_to(5000);
  this->other_controller_->start_single_valve(0, 30);

  this->advance_to(36000);
  this->expect_events({{0, "v0 on"},
                       {0, "p0 on"},
                       {5000, "w0 on"},
                       {10000, "v0 off"},
                       {13000, "v1 on"},
                       {23000, "v1 off"},
                       {35000, "w0 off"},
                       {35000, "p0 off"}});
}

// The overlap always happens in full, so a run shorter than it is lengthened to fit
TEST_F(SprinklerSequenceTest, RunTooShortForTheOverlapIsLengthened) {
  this->build({NO_PUMP, NO_PUMP, NO_PUMP});
  this->controller_->set_valve_overlap(4);
  for (size_t i = 0; i < 3; i++) {
    this->controller_->set_valve_run_duration(i, 3);
  }
  this->controller_->start_full_cycle();

  this->advance_to(13000);
  this->expect_events(
      {{0, "v0 on"}, {0, "v1 on"}, {4000, "v0 off"}, {4000, "v2 on"}, {8000, "v1 off"}, {8000, "v2 off"}});
}

// Quick skips must not pulse a valve: each one that opens gets its minimum run before it is left
TEST_F(SprinklerSequenceTest, SkipsWaitForTheMinimumRun) {
  this->build({NO_PUMP, NO_PUMP, NO_PUMP});
  this->controller_->set_valve_minimum_run_duration(5);
  this->controller_->start_full_cycle();

  this->advance_to(1000);
  this->controller_->next_valve();
  this->controller_->next_valve();
  this->advance_to(2000);
  EXPECT_EQ(this->controller_->active_valve(), optional<size_t>(0));

  this->advance_to(14000);
  this->expect_events({{0, "v0 on"}, {5000, "v0 off"}, {5000, "v2 on"}});
}

TEST_F(SprinklerSequenceTest, ShutdownDoesNotWaitForTheMinimumRun) {
  this->build({NO_PUMP, NO_PUMP, NO_PUMP});
  this->controller_->set_valve_minimum_run_duration(5);
  this->controller_->start_full_cycle();

  this->advance_to(1000);
  this->controller_->next_valve();
  this->controller_->shutdown(false);
  this->advance_to(7000);
  this->expect_events({{0, "v0 on"}, {1000, "v0 off"}});
}

TEST_F(SprinklerSequenceTest, RunBelowTheMinimumIsLengthened) {
  this->build({NO_PUMP});
  this->controller_->set_valve_minimum_run_duration(20);
  this->controller_->start_single_valve(0, 5);
  EXPECT_EQ(this->controller_->valve_run_duration_adjusted(0), 20U);

  this->advance_to(21000);
  this->expect_events({{0, "v0 on"}, {20000, "v0 off"}});
}

}  // namespace esphome::sprinkler::testing
