#include <gtest/gtest.h>

#include "esphome/components/script/script.h"

namespace esphome::script::testing {

// Stays running until release() is called, like a delay that never expires on its own.
class HoldAction : public Action<> {
 public:
  void play_complex() override {
    this->num_running_++;
    this->plays++;
  }
  void release() { this->play_next_(); }
  int plays{0};

 protected:
  void play() override {}
};

static int on_stop_calls = 0;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static void count_on_stop() { on_stop_calls++; }

class QueueingScriptOnStopTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->script_.set_max_runs(3);
    this->automation_.add_action(&this->hold_);
    on_stop_calls = 0;
    this->script_.set_on_stop(count_on_stop);
  }

  QueueingScript<> script_;
  Automation<> automation_{&this->script_};
  HoldAction hold_;
};

TEST_F(QueueingScriptOnStopTest, StopWhileRunningFiresOnStopOnceAndDropsQueuedRun) {
  this->script_.execute();
  this->script_.execute();
  ASSERT_EQ(this->hold_.plays, 1);

  this->script_.stop();
  EXPECT_EQ(on_stop_calls, 1);

  this->script_.loop();
  EXPECT_EQ(this->hold_.plays, 1);
}

// After one run ends, the next queued run only starts on the following loop() call
TEST_F(QueueingScriptOnStopTest, StopBetweenQueuedRunsFiresOnStop) {
  this->script_.execute();
  this->script_.execute();
  this->hold_.release();
  ASSERT_EQ(this->hold_.plays, 1);  // the queued run has not started yet

  this->script_.stop();
  EXPECT_EQ(on_stop_calls, 1);

  this->script_.loop();
  EXPECT_EQ(this->hold_.plays, 1);
}

TEST_F(QueueingScriptOnStopTest, StopWhenIdleDoesNotFireOnStop) {
  this->script_.stop();
  EXPECT_EQ(on_stop_calls, 0);
}

}  // namespace esphome::script::testing
