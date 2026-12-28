#include <gtest/gtest.h>

#include "esphome/components/script/script.h"

namespace esphome::script::testing {

namespace {

// Stays running until release() is called, like a delay that never expires on its own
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

class CountAction : public Action<> {
 public:
  void play() override { this->count++; }
  int count{0};
};

class QueuedScriptWaitTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->script_.set_max_runs(3);
    this->automation_.add_action(&this->hold_);
    this->after_wait_.add_actions({&this->wait_, &this->done_});
  }

  QueueingScript<> script_;
  Automation<> automation_{&this->script_};
  HoldAction hold_;
  ScriptWaitAction<QueueingScript<>> wait_{&this->script_};
  CountAction done_;
  ActionList<> after_wait_;
};

// Between two queued runs nothing is running until the script's next loop() starts the next one
TEST_F(QueuedScriptWaitTest, IsRunningBetweenQueuedRuns) {
  this->script_.execute();
  this->script_.execute();
  this->hold_.release();
  EXPECT_TRUE(this->script_.is_running());

  this->script_.loop();
  this->hold_.release();
  EXPECT_FALSE(this->script_.is_running());
}

TEST_F(QueuedScriptWaitTest, WaitEndsAfterTheLastQueuedRun) {
  this->script_.execute();
  this->script_.execute();
  this->script_.execute();
  this->after_wait_.play();

  this->hold_.release();
  this->wait_.loop();  // in the gap before the second run starts
  EXPECT_EQ(this->done_.count, 0);

  this->script_.loop();
  this->hold_.release();
  this->wait_.loop();
  EXPECT_EQ(this->done_.count, 0);

  this->script_.loop();
  this->hold_.release();
  this->wait_.loop();
  EXPECT_EQ(this->hold_.plays, 3);
  EXPECT_EQ(this->done_.count, 1);
}

TEST_F(QueuedScriptWaitTest, WaitEndsAfterStopDropsQueuedRuns) {
  this->script_.execute();
  this->script_.execute();
  this->after_wait_.play();

  this->script_.stop();
  this->wait_.loop();
  EXPECT_EQ(this->done_.count, 1);
  EXPECT_EQ(this->hold_.plays, 1);
}

}  // namespace

}  // namespace esphome::script::testing
