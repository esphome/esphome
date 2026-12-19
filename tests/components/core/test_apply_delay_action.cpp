#include <gtest/gtest.h>
#include <chrono>
#include <string>
#include <thread>
#include <vector>

#include "esphome/core/application.h"
#include "esphome/core/automation.h"
#include "esphome/core/base_automation.h"
#include "esphome/core/hal.h"

namespace esphome::core::testing {

namespace {

// A delay with merged runs, as the code generator declares it
template<auto Before, auto After, typename... Ts>
using ApplyDelayAction = ApplyAsyncAction<DelayAction<Ts...>, Before, After, Ts...>;

struct DelayState {
  std::vector<int> log{};
  ActionList<DelayState *> *stop_in_before{nullptr};
  ActionList<DelayState *> *stop_in_after{nullptr};
  // Restarted once from inside the run, like a script in restart mode executing itself
  ActionList<DelayState *> *restart_in_before{nullptr};
  ActionList<DelayState *> *restart_in_after{nullptr};
};

void restart(ActionList<DelayState *> *&list, DelayState *state) {
  ActionList<DelayState *> *to_restart = list;
  list = nullptr;
  to_restart->stop();
  to_restart->play(state);
}

// Generated-style run functions: one block per action, with a stop check between them
void before_run(const uint8_t &running, DelayState *const &state) {
  state->log.push_back(1);
  if (state->stop_in_before != nullptr)
    state->stop_in_before->stop();
  if (state->restart_in_before != nullptr)
    restart(state->restart_in_before, state);
  if (!running)
    return;
  state->log.push_back(2);
}

void after_run(const uint8_t &running, DelayState *const &state) {
  state->log.push_back(3);
  if (state->stop_in_after != nullptr)
    state->stop_in_after->stop();
  if (state->restart_in_after != nullptr)
    restart(state->restart_in_after, state);
  if (!running)
    return;
  state->log.push_back(4);
}

class RecordAction : public Action<DelayState *> {
 public:
  void play(DelayState *const &state) override { state->log.push_back(5); }
};

void run_scheduler() {
  std::this_thread::sleep_for(std::chrono::milliseconds(5));
  App.scheduler.call(millis());
}

template<auto Before, auto After> class ApplyDelayFixture {
 public:
  ApplyDelayFixture() {
    this->delay_.set_delay([](DelayState *) -> uint32_t { return 1; });
    this->list_.add_action(&this->delay_);
    this->list_.add_action(&this->next_);
  }
  ~ApplyDelayFixture() {
    this->list_.stop();
    App.scheduler.call(millis());
  }

  ApplyDelayAction<Before, After, DelayState *> delay_;
  RecordAction next_;
  ActionList<DelayState *> list_;
  DelayState state_;
};

}  // namespace

TEST(ApplyDelayAction, RunsBeforeThenDelayThenAfterThenTheChain) {
  ApplyDelayFixture<before_run, after_run> f;

  f.list_.play(&f.state_);
  EXPECT_EQ(f.state_.log, (std::vector<int>{1, 2}));
  EXPECT_TRUE(f.list_.is_running());

  run_scheduler();
  EXPECT_EQ(f.state_.log, (std::vector<int>{1, 2, 3, 4, 5}));
  EXPECT_FALSE(f.list_.is_running());
}

TEST(ApplyDelayAction, StopInBeforeSkipsTheDelay) {
  ApplyDelayFixture<before_run, after_run> f;
  f.state_.stop_in_before = &f.list_;

  f.list_.play(&f.state_);
  EXPECT_FALSE(f.list_.is_running());

  run_scheduler();
  EXPECT_EQ(f.state_.log, (std::vector<int>{1}));
}

TEST(ApplyDelayAction, StopDuringTheDelaySkipsAfter) {
  ApplyDelayFixture<before_run, after_run> f;

  f.list_.play(&f.state_);
  f.list_.stop();
  EXPECT_FALSE(f.list_.is_running());

  run_scheduler();
  EXPECT_EQ(f.state_.log, (std::vector<int>{1, 2}));
  EXPECT_FALSE(f.list_.is_running());
}

TEST(ApplyDelayAction, StopInOneAfterCancelsTheOtherPendingRun) {
  ApplyDelayFixture<before_run, after_run> f;

  // Two runs wait in the delay at once, as in a parallel script
  f.list_.play(&f.state_);
  f.list_.play(&f.state_);
  EXPECT_EQ(f.list_.num_running(), 2);
  f.state_.stop_in_after = &f.list_;

  run_scheduler();
  run_scheduler();
  // The first run stops in its After; the second never reaches After or the next action
  EXPECT_EQ(f.state_.log, (std::vector<int>{1, 2, 1, 2, 3}));
  EXPECT_FALSE(f.list_.is_running());
}

TEST(ApplyDelayAction, StopInAfterSkipsTheRestOfTheList) {
  ApplyDelayFixture<before_run, after_run> f;
  f.state_.stop_in_after = &f.list_;

  f.list_.play(&f.state_);
  run_scheduler();
  EXPECT_EQ(f.state_.log, (std::vector<int>{1, 2, 3}));
  EXPECT_FALSE(f.list_.is_running());
}

TEST(ApplyDelayAction, RestartInBeforeStopsOnlyTheOuterRun) {
  ApplyDelayFixture<before_run, after_run> f;
  f.state_.restart_in_before = &f.list_;

  f.list_.play(&f.state_);
  // The outer run stops after its first action; the restarted run reaches its delay
  EXPECT_EQ(f.state_.log, (std::vector<int>{1, 1, 2}));
  EXPECT_TRUE(f.list_.is_running());

  run_scheduler();
  EXPECT_EQ(f.state_.log, (std::vector<int>{1, 1, 2, 3, 4, 5}));
  EXPECT_FALSE(f.list_.is_running());
}

TEST(ApplyDelayAction, RestartInAfterStopsOnlyTheOuterRun) {
  ApplyDelayFixture<before_run, after_run> f;

  f.list_.play(&f.state_);
  f.state_.restart_in_after = &f.list_;
  run_scheduler();
  // The outer run stops after its first after-action; the restarted run waits in its delay
  EXPECT_EQ(f.state_.log, (std::vector<int>{1, 2, 3, 1, 2}));
  EXPECT_TRUE(f.list_.is_running());

  run_scheduler();
  EXPECT_EQ(f.state_.log, (std::vector<int>{1, 2, 3, 1, 2, 3, 4, 5}));
  EXPECT_FALSE(f.list_.is_running());
}

TEST(ApplyDelayAction, OnlyBefore) {
  ApplyDelayFixture<before_run, nullptr> f;

  f.list_.play(&f.state_);
  EXPECT_EQ(f.state_.log, (std::vector<int>{1, 2}));
  run_scheduler();
  EXPECT_EQ(f.state_.log, (std::vector<int>{1, 2, 5}));
}

TEST(ApplyDelayAction, OnlyAfter) {
  ApplyDelayFixture<nullptr, after_run> f;

  f.list_.play(&f.state_);
  EXPECT_TRUE(f.state_.log.empty());
  run_scheduler();
  EXPECT_EQ(f.state_.log, (std::vector<int>{3, 4, 5}));
}

void append_before(const uint8_t &running, std::string &text) { text += 'b'; }
std::string after_saw;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
void append_after(const uint8_t &running, std::string &text) {
  text += 'a';
  after_saw = text;
}

TEST(ApplyDelayAction, MutableReferenceArgument) {
  // Like a trigger that passes its data by mutable reference (opentherm before_send)
  ApplyDelayAction<append_before, append_after, std::string &> delay;
  delay.set_delay([](std::string &) -> uint32_t { return 1; });
  ActionList<std::string &> list;
  list.add_action(&delay);
  std::string text;

  list.play(text);
  EXPECT_EQ(text, "b");
  run_scheduler();
  // After changes the copy the delay keeps, like the actions after a plain delay
  EXPECT_EQ(after_saw, "ba");
  EXPECT_EQ(text, "b");
  EXPECT_FALSE(list.is_running());
}

TEST(ApplyDelayAction, SameSizeAsDelayAction) {
  EXPECT_EQ(sizeof(ApplyDelayAction<before_run, after_run, DelayState *>), sizeof(DelayAction<DelayState *>));
}

}  // namespace esphome::core::testing
