#include <gtest/gtest.h>
#include <string>
#include <vector>

#include "esphome/core/automation.h"
#include "esphome/core/base_automation.h"

namespace esphome::core::testing {

namespace {

struct WaitState {
  std::vector<int> log{};
  bool ready{false};
  ActionList<WaitState *> *stop_in_before{nullptr};
  ActionList<WaitState *> *stop_in_after{nullptr};
  // Restarted once from inside the run, like a script in restart mode executing itself
  ActionList<WaitState *> *restart_in_before{nullptr};
  ActionList<WaitState *> *restart_in_after{nullptr};
};

void restart(ActionList<WaitState *> *&list, WaitState *state) {
  ActionList<WaitState *> *to_restart = list;
  list = nullptr;
  to_restart->stop();
  to_restart->play(state);
}

// Generated-style run functions: one block per action, with a stop check between them
void before_run(const uint8_t &running, WaitState *const &state) {
  state->log.push_back(1);
  if (state->stop_in_before != nullptr)
    state->stop_in_before->stop();
  if (state->restart_in_before != nullptr)
    restart(state->restart_in_before, state);
  if (!running)
    return;
  state->log.push_back(2);
}

void after_run(const uint8_t &running, WaitState *const &state) {
  state->log.push_back(3);
  if (state->stop_in_after != nullptr)
    state->stop_in_after->stop();
  if (state->restart_in_after != nullptr)
    restart(state->restart_in_after, state);
  if (!running)
    return;
  state->log.push_back(4);
}

class ReadyCondition : public Condition<WaitState *> {
 public:
  bool check(WaitState *const &state) override { return state->ready; }
};

class RecordAction : public Action<WaitState *> {
 public:
  void play(WaitState *const &state) override { state->log.push_back(5); }
};

template<auto Before, auto After> class ApplyWaitUntilFixture {
 public:
  ApplyWaitUntilFixture() {
    this->list_.add_action(&this->wait_);
    this->list_.add_action(&this->next_);
  }

  ReadyCondition condition_;
  ApplyAsyncAction<WaitUntilAction<WaitState *>, Before, After, WaitState *> wait_{&this->condition_};
  RecordAction next_;
  ActionList<WaitState *> list_;
  WaitState state_;
};

}  // namespace

TEST(ApplyWaitUntilAction, RunsBeforeThenWaitsThenAfterThenTheChain) {
  ApplyWaitUntilFixture<before_run, after_run> f;

  f.list_.play(&f.state_);
  EXPECT_EQ(f.state_.log, (std::vector<int>{1, 2}));
  f.wait_.loop();
  EXPECT_EQ(f.state_.log, (std::vector<int>{1, 2}));
  EXPECT_TRUE(f.list_.is_running());

  f.state_.ready = true;
  f.wait_.loop();
  EXPECT_EQ(f.state_.log, (std::vector<int>{1, 2, 3, 4, 5}));
  EXPECT_FALSE(f.list_.is_running());
}

TEST(ApplyWaitUntilAction, ConditionAlreadyTrueContinuesAtOnce) {
  ApplyWaitUntilFixture<before_run, after_run> f;
  f.state_.ready = true;

  f.list_.play(&f.state_);
  EXPECT_EQ(f.state_.log, (std::vector<int>{1, 2, 3, 4, 5}));
  EXPECT_FALSE(f.list_.is_running());
}

TEST(ApplyWaitUntilAction, ElapsedTimeoutRunsAfter) {
  ApplyWaitUntilFixture<before_run, after_run> f;
  f.wait_.set_timeout_value([](WaitState *) -> uint32_t { return 0; });

  f.list_.play(&f.state_);
  EXPECT_EQ(f.state_.log, (std::vector<int>{1, 2, 3, 4, 5}));
  EXPECT_FALSE(f.list_.is_running());
}

TEST(ApplyWaitUntilAction, StopInBeforeSkipsTheWait) {
  ApplyWaitUntilFixture<before_run, after_run> f;
  f.state_.stop_in_before = &f.list_;
  f.state_.ready = true;

  f.list_.play(&f.state_);
  EXPECT_EQ(f.state_.log, (std::vector<int>{1}));
  EXPECT_FALSE(f.list_.is_running());
}

TEST(ApplyWaitUntilAction, StopDuringTheWaitSkipsAfter) {
  ApplyWaitUntilFixture<before_run, after_run> f;

  f.list_.play(&f.state_);
  f.list_.stop();
  EXPECT_FALSE(f.list_.is_running());

  f.state_.ready = true;
  f.wait_.loop();
  EXPECT_EQ(f.state_.log, (std::vector<int>{1, 2}));
}

TEST(ApplyWaitUntilAction, StopInOneAfterCancelsTheOtherQueuedRun) {
  ApplyWaitUntilFixture<before_run, after_run> f;

  // Two runs wait at once, as in a parallel script
  f.list_.play(&f.state_);
  f.list_.play(&f.state_);
  EXPECT_EQ(f.list_.num_running(), 2);
  f.state_.stop_in_after = &f.list_;

  f.state_.ready = true;
  f.wait_.loop();
  f.wait_.loop();
  EXPECT_EQ(f.state_.log, (std::vector<int>{1, 2, 1, 2, 3}));
  EXPECT_FALSE(f.list_.is_running());
}

TEST(ApplyWaitUntilAction, RestartInBeforeStopsOnlyTheOuterRun) {
  ApplyWaitUntilFixture<before_run, after_run> f;
  f.state_.restart_in_before = &f.list_;

  f.list_.play(&f.state_);
  EXPECT_EQ(f.state_.log, (std::vector<int>{1, 1, 2}));
  EXPECT_TRUE(f.list_.is_running());

  f.state_.ready = true;
  f.wait_.loop();
  EXPECT_EQ(f.state_.log, (std::vector<int>{1, 1, 2, 3, 4, 5}));
  EXPECT_FALSE(f.list_.is_running());
}

TEST(ApplyWaitUntilAction, RestartInAfterStopsOnlyTheOuterRun) {
  ApplyWaitUntilFixture<before_run, after_run> f;

  f.list_.play(&f.state_);
  f.state_.restart_in_after = &f.list_;
  f.state_.ready = true;
  f.wait_.loop();
  // The outer run stops in its After; the restarted run continues at once, as its condition holds
  EXPECT_EQ(f.state_.log, (std::vector<int>{1, 2, 3, 1, 2, 3, 4, 5}));
  EXPECT_FALSE(f.list_.is_running());
}

TEST(ApplyWaitUntilAction, OnlyAfter) {
  ApplyWaitUntilFixture<nullptr, after_run> f;

  f.list_.play(&f.state_);
  EXPECT_TRUE(f.state_.log.empty());
  f.state_.ready = true;
  f.wait_.loop();
  EXPECT_EQ(f.state_.log, (std::vector<int>{3, 4, 5}));
}

TEST(ApplyWaitUntilAction, SameSizeAsWaitUntilAction) {
  EXPECT_EQ((sizeof(ApplyAsyncAction<WaitUntilAction<WaitState *>, before_run, after_run, WaitState *>)),
            sizeof(WaitUntilAction<WaitState *>));
}

}  // namespace esphome::core::testing
