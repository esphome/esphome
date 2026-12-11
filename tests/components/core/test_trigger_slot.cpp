#include <gtest/gtest.h>

#include "esphome/core/automation.h"

namespace esphome::testing {

namespace {

int fn_value = 0;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

void record(const int &x) { fn_value = x; }

// Keeps running after play, like a delay, until stopped
class HoldAction : public Action<int> {
 public:
  void play_complex(const int &x) override {
    this->num_running_++;
    this->value = x;
  }
  void play(const int & /*x*/) override {}
  void stop() override { this->stopped = true; }

  int value{0};
  bool stopped{false};
};

}  // namespace

TEST(TriggerSlotTest, EmptyDoesNothing) {
  TriggerSlot<int> slot;
  slot.trigger(1);
  slot.stop_action();
  EXPECT_FALSE(slot.is_action_running());
}

TEST(TriggerSlotTest, FunctionRunsAndIsNeverRunning) {
  fn_value = 0;
  TriggerSlot<int> slot(record, nullptr);

  slot.trigger(7);

  EXPECT_EQ(fn_value, 7);
  EXPECT_FALSE(slot.is_action_running());
  slot.stop_action();
}

TEST(TriggerSlotTest, AutomationRunsStopsAndReportsRunning) {
  HoldAction action;
  Automation<int> automation;
  automation.add_action(&action);
  TriggerSlot<int> slot(nullptr, &automation);

  slot.trigger(5);

  EXPECT_EQ(action.value, 5);
  EXPECT_TRUE(slot.is_action_running());
  slot.stop_action();
  EXPECT_TRUE(action.stopped);
  EXPECT_FALSE(slot.is_action_running());
}

}  // namespace esphome::testing
