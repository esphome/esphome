#include <gtest/gtest.h>
#include <vector>

#include "esphome/components/script/script.h"

namespace esphome::script::testing {

namespace {

class FakeScript {
 public:
  bool is_running() const { return this->running; }
  bool running{true};
};

struct WaitState {
  std::vector<int> log{};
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

class RecordAction : public Action<WaitState *> {
 public:
  void play(WaitState *const &state) override { state->log.push_back(5); }
};

template<auto Before, auto After> class ApplyScriptWaitFixture {
 public:
  ApplyScriptWaitFixture() {
    this->list_.add_action(&this->wait_);
    this->list_.add_action(&this->next_);
  }

  FakeScript script_;
  static constexpr ApplyAsyncFns<WaitState *> ENTRY{Before, After};
  ApplyAsyncAction<ScriptWaitAction<FakeScript, WaitState *>, ApplyAsyncFns<WaitState *>, WaitState *> wait_{
      &ENTRY, &this->script_};
  RecordAction next_;
  ActionList<WaitState *> list_;
  WaitState state_;
};

}  // namespace

TEST(ApplyScriptWaitAction, RunsBeforeThenWaitsThenAfterThenTheChain) {
  ApplyScriptWaitFixture<before_run, after_run> f;

  f.list_.play(&f.state_);
  EXPECT_EQ(f.state_.log, (std::vector<int>{1, 2}));
  f.wait_.loop();
  EXPECT_EQ(f.state_.log, (std::vector<int>{1, 2}));
  EXPECT_TRUE(f.list_.is_running());

  f.script_.running = false;
  f.wait_.loop();
  EXPECT_EQ(f.state_.log, (std::vector<int>{1, 2, 3, 4, 5}));
  EXPECT_FALSE(f.list_.is_running());
}

TEST(ApplyScriptWaitAction, ScriptNotRunningContinuesAtOnce) {
  ApplyScriptWaitFixture<before_run, after_run> f;
  f.script_.running = false;

  f.list_.play(&f.state_);
  EXPECT_EQ(f.state_.log, (std::vector<int>{1, 2, 3, 4, 5}));
  EXPECT_FALSE(f.list_.is_running());
}

TEST(ApplyScriptWaitAction, StopInBeforeSkipsTheWait) {
  ApplyScriptWaitFixture<before_run, after_run> f;
  f.state_.stop_in_before = &f.list_;
  f.script_.running = false;

  f.list_.play(&f.state_);
  EXPECT_EQ(f.state_.log, (std::vector<int>{1}));
  EXPECT_FALSE(f.list_.is_running());
}

TEST(ApplyScriptWaitAction, StopDuringTheWaitSkipsAfter) {
  ApplyScriptWaitFixture<before_run, after_run> f;

  f.list_.play(&f.state_);
  f.list_.stop();
  EXPECT_FALSE(f.list_.is_running());

  f.script_.running = false;
  f.wait_.loop();
  EXPECT_EQ(f.state_.log, (std::vector<int>{1, 2}));
}

TEST(ApplyScriptWaitAction, StopInOneAfterCancelsTheOtherQueuedRun) {
  ApplyScriptWaitFixture<before_run, after_run> f;

  // Two runs wait at once, as in a parallel script
  f.list_.play(&f.state_);
  f.list_.play(&f.state_);
  EXPECT_EQ(f.list_.num_running(), 2);
  f.state_.stop_in_after = &f.list_;

  f.script_.running = false;
  f.wait_.loop();
  f.wait_.loop();
  EXPECT_EQ(f.state_.log, (std::vector<int>{1, 2, 1, 2, 3}));
  EXPECT_FALSE(f.list_.is_running());
}

TEST(ApplyScriptWaitAction, RestartInBeforeStopsOnlyTheOuterRun) {
  ApplyScriptWaitFixture<before_run, after_run> f;
  f.state_.restart_in_before = &f.list_;

  f.list_.play(&f.state_);
  EXPECT_EQ(f.state_.log, (std::vector<int>{1, 1, 2}));
  EXPECT_TRUE(f.list_.is_running());

  f.script_.running = false;
  f.wait_.loop();
  EXPECT_EQ(f.state_.log, (std::vector<int>{1, 1, 2, 3, 4, 5}));
  EXPECT_FALSE(f.list_.is_running());
}

TEST(ApplyScriptWaitAction, RestartInAfterStopsOnlyTheOuterRun) {
  ApplyScriptWaitFixture<before_run, after_run> f;

  f.list_.play(&f.state_);
  f.state_.restart_in_after = &f.list_;
  f.script_.running = false;
  f.wait_.loop();
  // The outer run stops in its After; the restarted run continues at once, as the script is not running
  EXPECT_EQ(f.state_.log, (std::vector<int>{1, 2, 3, 1, 2, 3, 4, 5}));
  EXPECT_FALSE(f.list_.is_running());
}

TEST(ApplyScriptWaitAction, OnlyAfter) {
  ApplyScriptWaitFixture<nullptr, after_run> f;

  f.list_.play(&f.state_);
  EXPECT_TRUE(f.state_.log.empty());
  f.script_.running = false;
  f.wait_.loop();
  EXPECT_EQ(f.state_.log, (std::vector<int>{3, 4, 5}));
}

TEST(ApplyScriptWaitAction, SizeIsTheScriptWaitActionAndAnEntryPointer) {
  // The fold keeps the script pointer, so it adds the pointer to its flash entry
  EXPECT_EQ(
      (sizeof(ApplyAsyncAction<ScriptWaitAction<FakeScript, WaitState *>, ApplyAsyncFns<WaitState *>, WaitState *>)),
      (sizeof(ScriptWaitAction<FakeScript, WaitState *>) + sizeof(void *)));
}

}  // namespace esphome::script::testing
