#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "esphome/components/script/script.h"

namespace esphome::script::testing {

// Records each run's argument and stays running until release(); the run started with `requeue_on` queues
// `requeue_with` from inside its own start. The argument is recorded after that requeue, so a run that still read
// its argument from the reused queue slot would record the new one.
class RecordHoldAction : public Action<std::string> {
 public:
  explicit RecordHoldAction(QueueingScript<std::string> *script) : script_(script) {}

  void play_complex(const std::string &x) override {
    this->num_running_++;
    if (x == this->requeue_on)
      this->script_->execute(this->requeue_with);
    this->seen.push_back(x);
  }
  void release() { this->play_next_(std::string()); }

  std::vector<std::string> seen;
  std::string requeue_on;
  std::string requeue_with;

 protected:
  void play(const std::string &x) override {}
  QueueingScript<std::string> *script_;
};

class QueueingScriptArgsTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->script_.set_max_runs(3);  // one running plus two queued slots
    this->automation_.add_action(&this->hold_);
  }

  // Ends the running instance and lets the script start the next queued one
  void finish_run() {
    this->hold_.release();
    this->script_.loop();
  }

  QueueingScript<std::string> script_;
  Automation<std::string> automation_{&this->script_};
  RecordHoldAction hold_{&this->script_};
};

TEST_F(QueueingScriptArgsTest, QueuedRunsGetTheirOwnArgumentsInOrder) {
  this->script_.execute("first run argument, longer than the small string buffer");
  this->script_.execute("second");
  this->script_.execute("third run argument, also longer than the small string buffer");
  this->script_.execute("rejected");  // queue full

  this->finish_run();
  this->finish_run();
  this->finish_run();

  EXPECT_EQ(this->hold_.seen,
            (std::vector<std::string>{"first run argument, longer than the small string buffer", "second",
                                      "third run argument, also longer than the small string buffer"}));
}

// The run dequeued from a full queue frees the slot a new execute() writes next; its argument must survive that
TEST_F(QueueingScriptArgsTest, RunThatQueuesIntoItsOwnSlotKeepsItsArgument) {
  this->hold_.requeue_on = "B";
  this->hold_.requeue_with = "D";
  this->script_.execute("A");
  this->script_.execute("B");
  this->script_.execute("C");

  this->finish_run();  // starts B, which queues D into the slot B came from
  this->finish_run();
  this->finish_run();

  EXPECT_EQ(this->hold_.seen, (std::vector<std::string>{"A", "B", "C", "D"}));
}

TEST_F(QueueingScriptArgsTest, StopDropsQueuedRunsAndQueueWorksAfterwards) {
  this->script_.execute("A");
  this->script_.execute("B");
  this->finish_run();  // ring read position is now past the first slot
  this->script_.execute("C");
  this->script_.execute("D");

  this->script_.stop();
  this->script_.loop();
  EXPECT_EQ(this->hold_.seen, (std::vector<std::string>{"A", "B"}));

  this->script_.execute("E");
  this->script_.execute("F");
  this->script_.execute("G");
  this->finish_run();
  this->finish_run();
  EXPECT_EQ(this->hold_.seen, (std::vector<std::string>{"A", "B", "E", "F", "G"}));
}

}  // namespace esphome::script::testing
