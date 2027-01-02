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
  /// Makes the switch shut this controller down whenever it is turned off, as a turn_off_action could
  void shutdown_when_turned_off(Sprinkler *controller) { this->controller_ = controller; }

 protected:
  void write_state(bool state) override {
    if (state != this->state) {
      this->events_->push_back({millis() - *this->start_, std::string(this->name_) + (state ? " on" : " off")});
    }
    this->publish_state(state);
    if (!state && this->controller_ != nullptr) {
      this->controller_->shutdown(false);
    }
  }

  Sprinkler *controller_{nullptr};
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
  void build_(std::initializer_list<int> pumps) {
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
  void add_other_controller_() {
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
    this->advance_(30000);
  }

  /// Moves the clock on to `ms` after the start of the test, running the scheduler as the main loop would
  void advance_to_(uint32_t ms) {
    while (millis() - this->start_ < ms) {
      delay(10);
      App.scheduler.call(millis());
    }
  }

  void advance_(uint32_t ms) { this->advance_to_(millis() - this->start_ + ms); }

  /// Checks the changes of state since the last check, in order, and when each one happened
  void expect_events_(const std::vector<Event> &expected) {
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
  this->build_({NO_PUMP, NO_PUMP, NO_PUMP});
  this->controller_->start_full_cycle();
  EXPECT_EQ(this->controller_->controller_state(), ACTIVE);
  EXPECT_EQ(this->controller_->active_valve(), optional<size_t>(0));
  this->advance_to_(4500);
  EXPECT_EQ(this->controller_->time_remaining_active_valve(), optional<uint32_t>(5));

  this->advance_to_(31000);
  this->expect_events_(
      {{0, "v0 on"}, {10000, "v0 off"}, {10000, "v1 on"}, {20000, "v1 off"}, {20000, "v2 on"}, {30000, "v2 off"}});
  EXPECT_EQ(this->controller_->controller_state(), IDLE);
  EXPECT_FALSE(this->controller_->active_valve().has_value());
}

// The pump must not drop out between valves that share it
TEST_F(SprinklerSequenceTest, SharedPumpStaysOnBetweenValves) {
  this->build_({0, 0, 0});
  this->controller_->set_pump_start_delay(3);
  this->controller_->set_valve_stop_delay(2);
  this->controller_->start_full_cycle();
  EXPECT_EQ(this->controller_->controller_state(), STARTING);

  this->advance_to_(36000);
  this->expect_events_({{0, "v0 on"},
                        {3000, "p0 on"},
                        {13000, "v1 on"},
                        {13000, "v0 off"},
                        {23000, "v2 on"},
                        {23000, "v1 off"},
                        {33000, "p0 off"},
                        {35000, "v2 off"}});
}

TEST_F(SprinklerSequenceTest, OverlapOpensNextValveEarly) {
  this->build_({NO_PUMP, NO_PUMP, NO_PUMP});
  this->controller_->set_valve_overlap(4);
  this->controller_->start_full_cycle();

  this->advance_to_(23000);
  this->expect_events_(
      {{0, "v0 on"}, {6000, "v1 on"}, {10000, "v0 off"}, {12000, "v2 on"}, {16000, "v1 off"}, {22000, "v2 off"}});
}

// Before the rewrite this configuration ended the cycle after the second valve
TEST_F(SprinklerSequenceTest, OverlapWithPumpDelaysRunsEveryValve) {
  this->build_({0, 0, 0});
  this->controller_->set_valve_overlap(3);
  this->controller_->set_pump_start_delay(2);
  this->controller_->set_valve_stop_delay(2);
  this->controller_->start_full_cycle();

  this->advance_to_(29000);
  this->expect_events_({{0, "v0 on"},
                        {2000, "p0 on"},
                        {9000, "v1 on"},
                        {12000, "v0 off"},
                        {16000, "v2 on"},
                        {19000, "v1 off"},
                        {26000, "p0 off"},
                        {28000, "v2 off"}});
}

TEST_F(SprinklerSequenceTest, PumpOffDuringOpenDelaySwitchesWithTheValves) {
  this->build_({0, 0});
  this->controller_->set_valve_open_delay(3);
  this->controller_->set_pump_switch_off_during_valve_open_delay(true);
  this->controller_->set_pump_start_delay(2);
  this->controller_->set_valve_stop_delay(2);
  this->controller_->start_full_cycle();

  this->advance_to_(30000);
  // The pump delays apply to the first start and the last stop only
  this->expect_events_({{0, "v0 on"},
                        {2000, "p0 on"},
                        {12000, "v0 off"},
                        {12000, "p0 off"},
                        {15000, "v1 on"},
                        {15000, "p0 on"},
                        {25000, "p0 off"},
                        {27000, "v1 off"}});
}

TEST_F(SprinklerSequenceTest, OpenDelayKeepsPumpOnAcrossTheGap) {
  this->build_({0, 0});
  this->controller_->set_valve_open_delay(3);
  this->controller_->set_valve_start_delay(2);
  this->controller_->start_full_cycle();

  this->advance_to_(8000);
  // Until v0's water stops it is the active valve
  EXPECT_EQ(this->controller_->active_valve(), optional<size_t>(0));
  this->advance_to_(13500);
  EXPECT_EQ(this->controller_->active_valve(), optional<size_t>(1));
  EXPECT_EQ(this->controller_->controller_state(), STARTING);
  this->advance_to_(26000);
  this->expect_events_(
      {{0, "p0 on"}, {2000, "v0 on"}, {12000, "v0 off"}, {15000, "v1 on"}, {25000, "v1 off"}, {25000, "p0 off"}});
}

TEST_F(SprinklerSequenceTest, DifferentPumpsOverlap) {
  this->build_({0, 1});
  this->controller_->set_valve_overlap(4);
  this->controller_->set_valve_start_delay(2);
  this->controller_->set_pump_stop_delay(1);
  this->controller_->start_full_cycle();

  this->advance_to_(30000);
  // v0 flows 2 s to 12 s; v1's pump starts 2 s ahead so that v1 flows from 8 s
  this->expect_events_({{0, "p0 on"},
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
  this->build_({0, 0, 0});
  this->controller_->set_valve_start_delay(5);
  for (size_t i = 0; i < 3; i++) {
    this->controller_->set_valve_run_duration(i, 5);
  }
  this->controller_->start_full_cycle();

  this->advance_to_(21000);
  this->expect_events_({{0, "p0 on"},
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
  this->build_({0, 0, 0});
  this->controller_->set_pump_stop_delay(2);
  this->controller_->start_single_valve(0);
  this->advance_to_(1000);
  this->controller_->next_valve();
  this->controller_->next_valve();
  EXPECT_EQ(this->controller_->active_valve(), optional<size_t>(2));
  EXPECT_TRUE(this->valve_sw_[2].state);

  this->advance_to_(14000);
  this->expect_events_({{0, "v0 on"},
                        {0, "p0 on"},
                        {1000, "v1 on"},
                        {1000, "v0 off"},
                        {1000, "v2 on"},
                        {1000, "v1 off"},
                        {11000, "v2 off"},
                        {13000, "p0 off"}});
}

TEST_F(SprinklerSequenceTest, SkipDuringStartFinishesTheStartFirst) {
  this->build_({0, 0, 0});
  this->controller_->set_valve_start_delay(3);
  this->controller_->start_single_valve(0);
  this->advance_to_(1000);
  this->controller_->next_valve();
  this->expect_events_({{0, "p0 on"}});

  this->advance_to_(14000);
  // The pump was started for v0, so v0 opens before the controller moves on
  this->expect_events_({{3000, "v0 on"}, {3000, "v1 on"}, {3000, "v0 off"}, {13000, "v1 off"}, {13000, "p0 off"}});
}

TEST_F(SprinklerSequenceTest, LatestRequestDuringStartWins) {
  this->build_({0, 0, 0});
  this->controller_->set_valve_start_delay(3);
  this->controller_->start_single_valve(0);
  this->advance_to_(1000);
  this->controller_->next_valve();
  this->controller_->next_valve();
  this->controller_->shutdown();

  this->advance_to_(5000);
  this->expect_events_({{0, "p0 on"}, {3000, "v0 on"}, {3000, "v0 off"}, {3000, "p0 off"}});
  EXPECT_EQ(this->controller_->controller_state(), IDLE);
}

TEST_F(SprinklerSequenceTest, UserSwitchUsesTheConfiguredOverlap) {
  this->build_({NO_PUMP, NO_PUMP});
  this->controller_->set_valve_overlap(4);
  this->controller_->start_single_valve(0);
  this->advance_to_(2000);
  this->controller_->start_single_valve(1);

  this->advance_to_(13000);
  this->expect_events_({{0, "v0 on"}, {2000, "v1 on"}, {6000, "v0 off"}, {12000, "v1 off"}});
}

TEST_F(SprinklerSequenceTest, PauseAndResumeRunTheRemainingTime) {
  this->build_({NO_PUMP, NO_PUMP});
  // The rest of a paused run is not lengthened to the minimum
  this->controller_->set_valve_minimum_run_duration(8);
  this->controller_->start_single_valve(0);
  this->advance_to_(4000);
  this->controller_->pause();
  EXPECT_EQ(this->controller_->paused_valve(), optional<size_t>(0));
  this->advance_to_(9000);
  this->controller_->resume();

  this->advance_to_(16000);
  // Whole seconds are kept, so the 5.9 s left at the pause resume as 5 s
  this->expect_events_({{0, "v0 on"}, {4000, "v0 off"}, {9000, "v0 on"}, {14000, "v0 off"}});
}

TEST_F(SprinklerSequenceTest, QueuedValveRunsBeforeTheRestOfTheCycle) {
  this->build_({NO_PUMP, NO_PUMP, NO_PUMP});
  this->controller_->start_full_cycle();
  this->advance_to_(1000);
  this->controller_->queue_valve(2, 5);

  this->advance_to_(36000);
  this->expect_events_({{0, "v0 on"},
                        {10000, "v0 off"},
                        {10000, "v2 on"},
                        {15000, "v2 off"},
                        {15000, "v1 on"},
                        {25000, "v1 off"},
                        {25000, "v2 on"},
                        {35000, "v2 off"}});
}

TEST_F(SprinklerSequenceTest, RepeatRunsTheCycleAgain) {
  this->build_({NO_PUMP, NO_PUMP});
  this->controller_->set_repeat(1);
  this->controller_->start_full_cycle();

  this->advance_to_(41000);
  this->expect_events_({{0, "v0 on"},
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
  this->build_({NO_PUMP, NO_PUMP, NO_PUMP});
  this->controller_->set_reverse(true);
  this->controller_->start_full_cycle();

  this->advance_to_(31000);
  this->expect_events_(
      {{0, "v2 on"}, {10000, "v2 off"}, {10000, "v1 on"}, {20000, "v1 off"}, {20000, "v0 on"}, {30000, "v0 off"}});
}

TEST_F(SprinklerSequenceTest, PumpSharedWithAnotherControllerStaysOnUntilBothAreDone) {
  this->build_({0});
  this->controller_->set_valve_stop_delay(2);
  this->add_other_controller_();

  this->controller_->start_single_valve(0);
  this->advance_to_(5000);
  this->other_controller_->start_single_valve(0);

  this->advance_to_(16000);
  // The pump keeps running for the other controller, so v0 closes at once instead of 2 s after the pump
  this->expect_events_(
      {{0, "v0 on"}, {0, "p0 on"}, {5000, "w0 on"}, {10000, "v0 off"}, {15000, "w0 off"}, {15000, "p0 off"}});
}

TEST_F(SprinklerSequenceTest, PumpSharedWithAnotherControllerThatStopsFirst) {
  this->build_({0});
  this->controller_->set_valve_stop_delay(2);
  this->add_other_controller_();

  this->controller_->start_single_valve(0);
  this->advance_to_(3000);
  this->other_controller_->start_single_valve(0, 4);

  this->advance_to_(13000);
  this->expect_events_(
      {{0, "v0 on"}, {0, "p0 on"}, {3000, "w0 on"}, {7000, "w0 off"}, {10000, "p0 off"}, {12000, "v0 off"}});
}

TEST_F(SprinklerSequenceTest, PumpSharedWithAnotherControllerDuringOverlap) {
  this->build_({0, 0});
  this->controller_->set_valve_overlap(3);
  this->add_other_controller_();

  this->controller_->start_full_cycle();
  this->advance_to_(5000);
  this->other_controller_->start_single_valve(0, 20);

  this->advance_to_(26000);
  this->expect_events_({{0, "v0 on"},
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
  this->build_({0, 0});
  this->controller_->set_valve_open_delay(3);
  this->controller_->set_pump_switch_off_during_valve_open_delay(true);
  this->add_other_controller_();

  this->controller_->start_full_cycle();
  this->advance_to_(5000);
  this->other_controller_->start_single_valve(0, 30);

  this->advance_to_(36000);
  this->expect_events_({{0, "v0 on"},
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
  this->build_({NO_PUMP, NO_PUMP, NO_PUMP});
  this->controller_->set_valve_overlap(4);
  for (size_t i = 0; i < 3; i++) {
    this->controller_->set_valve_run_duration(i, 3);
  }
  this->controller_->start_full_cycle();

  this->advance_to_(13000);
  this->expect_events_(
      {{0, "v0 on"}, {0, "v1 on"}, {4000, "v0 off"}, {4000, "v2 on"}, {8000, "v1 off"}, {8000, "v2 off"}});
}

// Quick skips must not pulse a valve: each one that opens gets its minimum run before it is left
TEST_F(SprinklerSequenceTest, SkipsWaitForTheMinimumRun) {
  this->build_({NO_PUMP, NO_PUMP, NO_PUMP});
  this->controller_->set_valve_minimum_run_duration(5);
  this->controller_->start_full_cycle();

  this->advance_to_(1000);
  this->controller_->next_valve();
  this->controller_->next_valve();
  this->advance_to_(2000);
  EXPECT_EQ(this->controller_->active_valve(), optional<size_t>(0));

  this->advance_to_(14000);
  this->expect_events_({{0, "v0 on"}, {5000, "v0 off"}, {5000, "v2 on"}});
}

TEST_F(SprinklerSequenceTest, ShutdownDoesNotWaitForTheMinimumRun) {
  this->build_({NO_PUMP, NO_PUMP, NO_PUMP});
  this->controller_->set_valve_minimum_run_duration(5);
  this->controller_->start_full_cycle();

  this->advance_to_(1000);
  this->controller_->next_valve();
  this->controller_->shutdown(false);
  this->advance_to_(7000);
  this->expect_events_({{0, "v0 on"}, {1000, "v0 off"}});
}

TEST_F(SprinklerSequenceTest, RunBelowTheMinimumIsLengthened) {
  this->build_({NO_PUMP});
  this->controller_->set_valve_minimum_run_duration(20);
  this->controller_->start_single_valve(0, 5);
  EXPECT_EQ(this->controller_->valve_run_duration_adjusted(0), 20U);

  this->advance_to_(21000);
  this->expect_events_({{0, "v0 on"}, {20000, "v0 off"}});
}

// A repeat with one valve picks the valve that is already open: it must stay open, with its pump
TEST_F(SprinklerSequenceTest, RepeatWithOneValveKeepsItOpen) {
  this->build_({0});
  this->controller_->set_repeat(1);
  this->controller_->start_full_cycle();

  this->advance_to_(21000);
  this->expect_events_({{0, "v0 on"}, {0, "p0 on"}, {20000, "v0 off"}, {20000, "p0 off"}});
}

TEST_F(SprinklerSequenceTest, SameValveQueuedTwiceKeepsItOpen) {
  this->build_({NO_PUMP, 0});
  this->controller_->set_valve_overlap(3);
  this->controller_->queue_valve(1, 5);
  this->controller_->queue_valve(1, 5);
  this->controller_->start_from_queue();

  this->advance_to_(11000);
  this->expect_events_({{0, "v1 on"}, {0, "p0 on"}, {10000, "v1 off"}, {10000, "p0 off"}});
}

// The valve has had water since 0 s, so the run that started over at 8 s does not hold the request back
TEST_F(SprinklerSequenceTest, RunStartedOverInPlaceDoesNotRestartTheMinimumRun) {
  this->build_({NO_PUMP, NO_PUMP});
  this->controller_->set_valve_minimum_run_duration(5);
  this->controller_->queue_valve(0, 8);
  this->controller_->queue_valve(0, 8);
  this->controller_->start_from_queue();
  this->advance_to_(9000);
  this->controller_->start_single_valve(1);

  this->advance_to_(10000);
  this->expect_events_({{0, "v0 on"}, {9000, "v0 off"}, {9000, "v1 on"}});
}

TEST_F(SprinklerSequenceTest, ShutdownWhileIdleSwitchesEverythingOff) {
  this->build_({0});
  this->valve_sw_[0].turn_on();
  this->pump_sw_[0].turn_on();
  this->events_.clear();

  this->controller_->shutdown(true);
  this->expect_events_({{0, "v0 off"}, {0, "p0 off"}});
}

TEST_F(SprinklerSequenceTest, CycleTimeDoesNotWrapWhenTheOverlapIsLongerThanTheRuns) {
  this->build_({NO_PUMP, NO_PUMP, NO_PUMP});
  this->controller_->set_valve_overlap(4);
  this->controller_->set_multiplier(0.1f);
  EXPECT_EQ(this->controller_->total_cycle_time_all_valves(), 0U);
  EXPECT_EQ(this->controller_->total_cycle_time_enabled_valves(), 0U);
  this->controller_->queue_valve(0, 1);
  this->controller_->queue_valve(1, 1);
  EXPECT_EQ(this->controller_->total_queue_time(), 0U);
}

TEST_F(SprinklerSequenceTest, QueueTimeUsesTheMinimumRun) {
  this->build_({NO_PUMP, NO_PUMP});
  this->controller_->set_valve_minimum_run_duration(20);
  this->controller_->queue_valve(0, 5);
  EXPECT_EQ(this->controller_->total_queue_time(), 20U);
}

TEST_F(SprinklerSequenceTest, MultiplierOfZeroNeverWatersEvenWithAMinimumRun) {
  this->build_({NO_PUMP, NO_PUMP, NO_PUMP});
  this->controller_->set_valve_minimum_run_duration(5);
  this->controller_->set_multiplier(0.0f);
  this->controller_->next_valve();
  this->controller_->previous_valve();
  this->advance_to_(8000);
  this->expect_events_({});
  EXPECT_EQ(this->controller_->controller_state(), IDLE);
}

// A multiplier above zero never rounds a run down to nothing
TEST_F(SprinklerSequenceTest, VerySmallMultiplierRunsTheMinimum) {
  this->build_({NO_PUMP, NO_PUMP});
  this->controller_->set_valve_minimum_run_duration(5);
  this->controller_->set_multiplier(0.01f);
  this->controller_->start_full_cycle();

  this->advance_to_(11000);
  this->expect_events_({{0, "v0 on"}, {5000, "v0 off"}, {5000, "v1 on"}, {10000, "v1 off"}});
}

// The time remaining is taken when the water stops, which is after the handover in progress
TEST_F(SprinklerSequenceTest, PauseDuringAHandoverSavesWhatIsLeft) {
  this->build_({0, 0});
  this->controller_->set_valve_overlap(4);
  this->controller_->start_full_cycle();
  this->advance_to_(7000);
  this->controller_->pause();

  this->advance_to_(15000);
  this->expect_events_(
      {{0, "v0 on"}, {0, "p0 on"}, {6000, "v1 on"}, {10000, "v0 off"}, {10000, "v1 off"}, {10000, "p0 off"}});
  // v1 had water for 4 s of its 10 s; the rest is kept in whole seconds
  this->controller_->resume();
  this->advance_to_(22000);
  this->expect_events_({{15000, "v1 on"}, {15000, "p0 on"}, {20000, "v1 off"}, {20000, "p0 off"}});
}

// Queueing a valve on another pump moves the handover forward: it needs the pump start delay and the overlap
TEST_F(SprinklerSequenceTest, ValveQueuedLateInARunStartsItsHandoverAtOnce) {
  this->build_({0, 1});
  this->controller_->set_pump_start_delay(3);
  this->controller_->set_valve_overlap(2);
  this->controller_->start_single_valve(0);
  this->controller_->set_queue_enable(true);
  // v0's water runs from 3 s to 13 s, so a handover with a 5 s lead was due at 8 s
  this->advance_to_(10000);
  this->controller_->queue_valve(1, 5);

  this->advance_to_(19000);
  this->expect_events_({{0, "v0 on"},
                        {3000, "p0 on"},
                        {10000, "v1 on"},
                        {13000, "p1 on"},
                        {15000, "v0 off"},
                        {15000, "p0 off"},
                        {18000, "v1 off"},
                        {18000, "p1 off"}});
}

// The run's own handover comes before the minimum run is over: it must go to the valve that was selected
TEST_F(SprinklerSequenceTest, HeldSkipIsNotOvertakenByAutoAdvance) {
  this->build_({NO_PUMP, NO_PUMP, NO_PUMP});
  this->controller_->set_valve_minimum_run_duration(10);
  this->controller_->set_valve_overlap(3);
  this->controller_->start_full_cycle();
  this->advance_to_(1000);
  this->controller_->next_valve();
  this->controller_->next_valve();

  this->advance_to_(13000);
  this->expect_events_({{0, "v0 on"}, {7000, "v2 on"}, {10000, "v0 off"}});
}

// The rest of a paused run may be shorter than the minimum run
TEST_F(SprinklerSequenceTest, HeldSkipDuringAResumedRunGoesToTheSelectedValve) {
  this->build_({NO_PUMP, NO_PUMP, NO_PUMP});
  this->controller_->set_valve_minimum_run_duration(8);
  this->controller_->set_valve_overlap(3);
  this->controller_->start_full_cycle();
  this->advance_to_(2000);
  this->controller_->pause();
  this->advance_to_(10000);
  // 7 s are left, less than the minimum run of 8 s
  this->controller_->resume();
  this->advance_to_(10500);
  this->controller_->next_valve();
  this->controller_->next_valve();

  this->advance_to_(18000);
  this->expect_events_({{0, "v0 on"}, {2000, "v0 off"}, {10000, "v0 on"}, {14000, "v2 on"}, {17000, "v0 off"}});
}

TEST_F(SprinklerSequenceTest, ResumeOrStartDuringAPendingPauseCarriesOn) {
  this->build_({0, 0});
  this->controller_->set_valve_overlap(4);
  this->controller_->start_full_cycle();
  this->advance_to_(7000);
  this->controller_->pause();
  this->advance_to_(8000);
  this->controller_->resume_or_start_full_cycle();

  this->advance_to_(17000);
  this->expect_events_(
      {{0, "v0 on"}, {0, "p0 on"}, {6000, "v1 on"}, {10000, "v0 off"}, {16000, "v1 off"}, {16000, "p0 off"}});
}

// v0's water runs from 3 s to 13 s, so a handover with a 5 s lead was due at 8 s
TEST_F(SprinklerSequenceTest, FullCycleStartedLateInARunStartsItsHandoverAtOnce) {
  this->build_({0, 1});
  this->controller_->set_pump_start_delay(3);
  this->controller_->set_valve_overlap(2);
  this->controller_->start_single_valve(0);
  this->advance_to_(10000);
  this->controller_->start_full_cycle();

  this->advance_to_(16000);
  this->expect_events_(
      {{0, "v0 on"}, {3000, "p0 on"}, {10000, "v1 on"}, {13000, "p1 on"}, {15000, "v0 off"}, {15000, "p0 off"}});
}

TEST_F(SprinklerSequenceTest, ValveWithARunDurationOfZeroIsPassedOver) {
  this->build_({NO_PUMP, NO_PUMP, NO_PUMP});
  this->controller_->set_valve_run_duration(1, 0);
  this->controller_->start_full_cycle();

  this->advance_to_(21000);
  this->expect_events_({{0, "v0 on"}, {10000, "v0 off"}, {10000, "v2 on"}, {20000, "v2 off"}});
}

TEST_F(SprinklerSequenceTest, QueuedValveWithARunDurationOfZeroDoesNotBlockTheQueue) {
  this->build_({NO_PUMP, NO_PUMP, NO_PUMP});
  this->controller_->set_valve_run_duration(1, 0);
  this->controller_->queue_valve(1, nullopt);
  this->controller_->queue_valve(2, 5);
  this->controller_->start_from_queue();

  this->advance_to_(6000);
  this->expect_events_({{0, "v2 on"}, {5000, "v2 off"}});
}

// The shutdown turns the pump off, which asks for a shutdown again; this must settle instead of going round forever
TEST_F(SprinklerSequenceTest, PumpThatShutsTheControllerDownWhenTurnedOffDoesNotLoop) {
  this->build_({0});
  this->pump_sw_[0].shutdown_when_turned_off(this->controller_.get());

  this->controller_->shutdown(true);
  EXPECT_EQ(this->controller_->controller_state(), IDLE);

  this->controller_->start_full_cycle();
  this->advance_to_(11000);
  this->expect_events_({{0, "v0 on"}, {0, "p0 on"}, {10000, "v0 off"}, {10000, "p0 off"}});
  EXPECT_EQ(this->controller_->controller_state(), IDLE);
  this->pump_sw_[0].shutdown_when_turned_off(nullptr);
}

TEST_F(SprinklerSequenceTest, PauseInTheLastSecondDoesNotResumeTheFullRun) {
  this->build_({NO_PUMP});
  this->controller_->start_full_cycle();
  this->advance_to_(9500);
  this->controller_->pause();
  this->advance_to_(12000);
  this->controller_->resume();

  this->advance_to_(15000);
  this->expect_events_({{0, "v0 on"}, {9500, "v0 off"}, {12000, "v0 on"}, {13000, "v0 off"}});
}

TEST_F(SprinklerSequenceTest, CycleTimeLeavesOutAValveWithARunDurationOfZero) {
  this->build_({NO_PUMP, NO_PUMP, NO_PUMP});
  this->controller_->set_valve_open_delay(5);
  this->controller_->set_valve_run_duration(1, 0);
  EXPECT_EQ(this->controller_->total_cycle_time_all_valves(), 25U);
  EXPECT_EQ(this->controller_->total_cycle_time_enabled_valves(), 25U);
}

// Until v0's water stops it is still the active valve, but the controller is already moving to v1
TEST_F(SprinklerSequenceTest, StartSingleValveForTheValveBeingLeftIsKept) {
  this->build_({0, 1});
  this->controller_->set_pump_start_delay(3);
  this->controller_->start_full_cycle();
  this->advance_to_(11000);
  EXPECT_EQ(this->controller_->active_valve(), optional<size_t>(0));
  this->controller_->start_single_valve(0);

  this->advance_to_(20000);
  this->expect_events_({{0, "v0 on"},
                        {3000, "p0 on"},
                        {10000, "v1 on"},
                        {13000, "v0 off"},
                        {13000, "p0 off"},
                        {13000, "p1 on"},
                        {13000, "v0 on"},
                        {16000, "v1 off"},
                        {16000, "p1 off"},
                        {16000, "p0 on"}});
}

}  // namespace esphome::sprinkler::testing
