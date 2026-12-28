#include <gtest/gtest.h>

#include <vector>

#include "esphome/components/script/script.h"

namespace esphome::script::testing {

// A script without parameters keeps no queue storage: the count of waiting runs is its whole queue
static_assert(sizeof(QueueingScript<>) < sizeof(QueueingScript<int>));

// Records each run's arguments and stays running until release(), like a delay that never expires on its own
template<typename... Ts> class RecordHoldAction : public Action<Ts...> {
 public:
  void play_complex(const Ts &...x) override {
    this->num_running_++;
    this->runs.emplace_back(x...);
  }
  void release() { this->play_next_(Ts{}...); }

  std::vector<std::tuple<Ts...>> runs;

 protected:
  void play(const Ts &...x) override {}
};

template<typename... Ts> class QueuedScriptTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->script_.set_max_runs(3);  // one running plus two queued
    this->automation_.add_action(&this->hold_);
  }

  // Ends the running instance and lets the script start the next queued one
  void finish_run_() {
    this->hold_.release();
    this->script_.loop();
  }

  QueueingScript<Ts...> script_;
  Automation<Ts...> automation_{&this->script_};
  RecordHoldAction<Ts...> hold_;
};

using QueuedScriptNoArgsTest = QueuedScriptTest<>;
using QueuedScriptIntTest = QueuedScriptTest<int>;

TEST_F(QueuedScriptNoArgsTest, QueuedRunsEachRunOnceAndFullQueueRejects) {
  this->script_.execute();
  this->script_.execute();
  this->script_.execute();
  this->script_.execute();  // one running plus two queued: rejected
  EXPECT_EQ(this->hold_.runs.size(), 1u);

  this->finish_run_();
  EXPECT_EQ(this->hold_.runs.size(), 2u);
  this->finish_run_();
  EXPECT_EQ(this->hold_.runs.size(), 3u);
  this->finish_run_();
  EXPECT_EQ(this->hold_.runs.size(), 3u);
  EXPECT_FALSE(this->script_.is_running());
}

TEST_F(QueuedScriptNoArgsTest, StopDropsQueuedRunsAndQueueWorksAfterwards) {
  this->script_.execute();
  this->script_.execute();
  this->script_.stop();
  this->script_.loop();
  EXPECT_EQ(this->hold_.runs.size(), 1u);

  this->script_.execute();
  this->script_.execute();
  this->finish_run_();
  EXPECT_EQ(this->hold_.runs.size(), 3u);
}

TEST_F(QueuedScriptIntTest, QueuedRunsGetTheirArgumentsInOrder) {
  this->script_.execute(1);
  this->script_.execute(2);
  this->script_.execute(3);
  this->finish_run_();       // 2 runs, 3 waits in the second slot
  this->script_.execute(4);  // written to the first slot: the ring wraps
  this->finish_run_();
  this->finish_run_();

  EXPECT_EQ(this->hold_.runs, (std::vector<std::tuple<int>>{{1}, {2}, {3}, {4}}));
}

// Counts copies; a move is free, like a std::string parameter
struct CopyCounter {
  static inline int copies = 0;
  CopyCounter() = default;
  CopyCounter(const CopyCounter & /*other*/) { copies++; }
  CopyCounter(CopyCounter &&) noexcept = default;
  CopyCounter &operator=(const CopyCounter &) = default;
  CopyCounter &operator=(CopyCounter &&) noexcept = default;
  ~CopyCounter() = default;
};

template<typename T> class CountHoldAction : public Action<T> {
 public:
  void play_complex(const T & /*x*/) override {
    this->num_running_++;
    this->runs++;
  }
  void release() {
    CopyCounter arg;
    this->play_next_(arg);
  }
  int runs{0};

 protected:
  void play(const T & /*x*/) override {}
};

TEST(QueuedScriptCopyTest, QueuedArgumentIsMovedNotCopied) {
  QueueingScript<CopyCounter> script;
  script.set_max_runs(2);
  Automation<CopyCounter> automation{&script};
  CountHoldAction<CopyCounter> hold;
  automation.add_action(&hold);

  CopyCounter::copies = 0;
  script.execute(CopyCounter{});
  script.execute(CopyCounter{});  // queued
  hold.release();
  script.loop();

  EXPECT_EQ(hold.runs, 2);
  EXPECT_EQ(CopyCounter::copies, 0);
}

// A non-const reference parameter is queued as a reference; moving it would not compile
TEST(QueuedScriptCopyTest, QueuedReferenceArgumentIsKept) {
  QueueingScript<CopyCounter &> script;
  script.set_max_runs(2);
  Automation<CopyCounter &> automation{&script};
  CountHoldAction<CopyCounter &> hold;
  automation.add_action(&hold);

  CopyCounter first;
  CopyCounter second;
  CopyCounter::copies = 0;
  script.execute(first);
  script.execute(second);  // queued
  hold.release();
  script.loop();

  EXPECT_EQ(hold.runs, 2);
  EXPECT_EQ(CopyCounter::copies, 0);
}

}  // namespace esphome::script::testing
