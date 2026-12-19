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

struct RunState {
  std::vector<int> log{};
  ActionList<RunState *> *stop_in_before{nullptr};
  ActionList<RunState *> *stop_in_after{nullptr};
  // Restarted once from inside the run, like a script in restart mode executing itself
  ActionList<RunState *> *restart_in_before{nullptr};
  ActionList<RunState *> *restart_in_after{nullptr};
};

void restart(ActionList<RunState *> *&list, RunState *state) {
  ActionList<RunState *> *to_restart = list;
  list = nullptr;
  to_restart->stop();
  to_restart->play(state);
}

// Generated-style run functions: one block per action, with a stop check between them
void before_run(const uint8_t &running, RunState *const &state) {
  state->log.push_back(1);
  if (state->stop_in_before != nullptr)
    state->stop_in_before->stop();
  if (state->restart_in_before != nullptr)
    restart(state->restart_in_before, state);
  if (!running)
    return;
  state->log.push_back(2);
}

void after_run(const uint8_t &running, RunState *const &state) {
  state->log.push_back(3);
  if (state->stop_in_after != nullptr)
    state->stop_in_after->stop();
  if (state->restart_in_after != nullptr)
    restart(state->restart_in_after, state);
  if (!running)
    return;
  state->log.push_back(4);
}

class RecordAction : public Action<RunState *> {
 public:
  void play(RunState *const &state) override { state->log.push_back(5); }
};

void run_scheduler() {
  std::this_thread::sleep_for(std::chrono::milliseconds(5));
  App.scheduler.call(millis());
}

/// Each kind of wait: its plain action, a holder of the folded action, and end_wait(), which lets every pending
/// wait end and stay open for later runs.
struct DelayKind {
  using Plain = DelayAction<RunState *>;
  // The entry pointer replaces the duration
  static constexpr size_t EXTRA_SIZE = 0;
  template<auto Before, auto After> struct Wait {
    void end_wait() { run_scheduler(); }
    using Folded = ApplyDelayAction<RunState *>;
    static constexpr ApplyDelayEntry<RunState *> ENTRY{{Before, After}, [](RunState *) -> uint32_t { return 1; }};
    Folded action{&ENTRY};
  };
};

/// A minimal queued wait, standing in for wait_until and script.wait: loop() continues every queued run.
class QueuedTestAction : public QueuedAsyncAction<RunState *> {
 public:
  void play_complex(RunState *const &state) override {
    this->num_running_++;
    this->wait_(this, state);
  }
  void loop() override {
    // Moved out first, as a continued run can queue again or stop this action
    std::vector<RunState *> queue = std::move(this->queue_);
    this->queue_.clear();
    for (RunState *state : queue)
      this->resume_(state);
  }
  void stop() override { this->queue_.clear(); }

 protected:
  void wait_(const void * /*self*/, RunState *const &state) { this->queue_.push_back(state); }

  std::vector<RunState *> queue_;
};

struct QueuedKind {
  using Plain = QueuedTestAction;
  // The test action has no constant member for the entry pointer to replace
  static constexpr size_t EXTRA_SIZE = sizeof(void *);
  template<auto Before, auto After> struct Wait {
    // The queued resume: the virtual resume_ that ApplyAsyncAction overrides
    void end_wait() { this->action.loop(); }
    using Folded = ApplyAsyncAction<Plain, ApplyAsyncFns<RunState *>, RunState *>;
    static constexpr ApplyAsyncFns<RunState *> ENTRY{Before, After};
    Folded action{&ENTRY};
  };
};

class ReadyCondition : public Condition<RunState *> {
 public:
  bool check(RunState *const & /*state*/) override { return this->ready; }
  bool ready{false};
};

uint32_t no_timeout_yet(RunState * /*state*/) { return 1000000; }

struct WaitUntilKind {
  using Plain = WaitUntilAction<RunState *>;
  // The entry pointer replaces the timeout
  static constexpr size_t EXTRA_SIZE = 0;
  template<auto Before, auto After, auto Timeout = nullptr> struct Wait {
    // The queued resume: loop() continues the waits whose condition now holds
    void end_wait() {
      this->condition.ready = true;
      this->action.loop();
    }
    using Folded = ApplyWaitUntilAction<RunState *>;
    static constexpr ApplyWaitUntilEntry<RunState *> ENTRY{{Before, After}, Timeout};
    ReadyCondition condition;
    Folded action{&ENTRY, &this->condition};
  };
};

/// A wait between a run and the next action; `Options` go to the kind's Wait (a wait_until's timeout).
template<class Kind, auto Before, auto After, auto... Options> class Fixture {
 public:
  Fixture() {
    this->list_.add_action(&this->wait_.action);
    this->list_.add_action(&this->next_);
  }
  ~Fixture() {
    this->list_.stop();
    App.scheduler.call(millis());
  }

  typename Kind::template Wait<Before, After, Options...> wait_;
  RecordAction next_;
  ActionList<RunState *> list_;
  RunState state_;
};

}  // namespace

template<class Kind> class ApplyAsyncActionTest : public ::testing::Test {};
using AsyncKinds = ::testing::Types<DelayKind, QueuedKind, WaitUntilKind>;
TYPED_TEST_SUITE(ApplyAsyncActionTest, AsyncKinds);

TYPED_TEST(ApplyAsyncActionTest, RunsBeforeThenWaitsThenAfterThenTheChain) {
  Fixture<TypeParam, before_run, after_run> f;

  f.list_.play(&f.state_);
  EXPECT_EQ(f.state_.log, (std::vector<int>{1, 2}));
  EXPECT_TRUE(f.list_.is_running());

  f.wait_.end_wait();
  EXPECT_EQ(f.state_.log, (std::vector<int>{1, 2, 3, 4, 5}));
  EXPECT_FALSE(f.list_.is_running());
}

TYPED_TEST(ApplyAsyncActionTest, StopInBeforeSkipsTheWait) {
  Fixture<TypeParam, before_run, after_run> f;
  f.state_.stop_in_before = &f.list_;

  f.list_.play(&f.state_);
  EXPECT_FALSE(f.list_.is_running());

  f.wait_.end_wait();
  EXPECT_EQ(f.state_.log, (std::vector<int>{1}));
}

TYPED_TEST(ApplyAsyncActionTest, StopDuringTheWaitSkipsAfter) {
  Fixture<TypeParam, before_run, after_run> f;

  f.list_.play(&f.state_);
  f.list_.stop();
  EXPECT_FALSE(f.list_.is_running());

  f.wait_.end_wait();
  EXPECT_EQ(f.state_.log, (std::vector<int>{1, 2}));
  EXPECT_FALSE(f.list_.is_running());
}

TYPED_TEST(ApplyAsyncActionTest, StopInOneAfterCancelsTheOtherPendingRun) {
  Fixture<TypeParam, before_run, after_run> f;

  // Two runs wait at once, as in a parallel script
  f.list_.play(&f.state_);
  f.list_.play(&f.state_);
  EXPECT_EQ(f.list_.num_running(), 2);
  f.state_.stop_in_after = &f.list_;

  f.wait_.end_wait();
  f.wait_.end_wait();
  // The first run stops in its After; the second never reaches After or the next action
  EXPECT_EQ(f.state_.log, (std::vector<int>{1, 2, 1, 2, 3}));
  EXPECT_FALSE(f.list_.is_running());
}

TYPED_TEST(ApplyAsyncActionTest, StopInAfterSkipsTheRestOfTheList) {
  Fixture<TypeParam, before_run, after_run> f;
  f.state_.stop_in_after = &f.list_;

  f.list_.play(&f.state_);
  f.wait_.end_wait();
  EXPECT_EQ(f.state_.log, (std::vector<int>{1, 2, 3}));
  EXPECT_FALSE(f.list_.is_running());
}

TYPED_TEST(ApplyAsyncActionTest, RestartInBeforeStopsOnlyTheOuterRun) {
  Fixture<TypeParam, before_run, after_run> f;
  f.state_.restart_in_before = &f.list_;

  f.list_.play(&f.state_);
  // The outer run stops after its first action; the restarted run reaches its wait
  EXPECT_EQ(f.state_.log, (std::vector<int>{1, 1, 2}));
  EXPECT_TRUE(f.list_.is_running());

  f.wait_.end_wait();
  EXPECT_EQ(f.state_.log, (std::vector<int>{1, 1, 2, 3, 4, 5}));
  EXPECT_FALSE(f.list_.is_running());
}

TYPED_TEST(ApplyAsyncActionTest, RestartInAfterStopsOnlyTheOuterRun) {
  Fixture<TypeParam, before_run, after_run> f;

  f.list_.play(&f.state_);
  f.state_.restart_in_after = &f.list_;
  f.wait_.end_wait();
  f.wait_.end_wait();
  // The outer run stops after its first after-action; the restarted run goes through once
  EXPECT_EQ(f.state_.log, (std::vector<int>{1, 2, 3, 1, 2, 3, 4, 5}));
  EXPECT_FALSE(f.list_.is_running());
}

TYPED_TEST(ApplyAsyncActionTest, OnlyBefore) {
  Fixture<TypeParam, before_run, nullptr> f;

  f.list_.play(&f.state_);
  EXPECT_EQ(f.state_.log, (std::vector<int>{1, 2}));
  f.wait_.end_wait();
  EXPECT_EQ(f.state_.log, (std::vector<int>{1, 2, 5}));
}

TYPED_TEST(ApplyAsyncActionTest, OnlyAfter) {
  Fixture<TypeParam, nullptr, after_run> f;

  f.list_.play(&f.state_);
  EXPECT_TRUE(f.state_.log.empty());
  f.wait_.end_wait();
  EXPECT_EQ(f.state_.log, (std::vector<int>{3, 4, 5}));
}

TYPED_TEST(ApplyAsyncActionTest, SameSizeAsThePlainAction) {
  EXPECT_EQ(sizeof(typename TypeParam::template Wait<before_run, after_run>::Folded),
            sizeof(typename TypeParam::Plain) + TypeParam::EXTRA_SIZE);
}

TEST(ApplyAsyncWaitUntilAction, ConditionAlreadyTrueContinuesAtOnce) {
  Fixture<WaitUntilKind, before_run, after_run> f;
  f.wait_.condition.ready = true;

  f.list_.play(&f.state_);
  EXPECT_EQ(f.state_.log, (std::vector<int>{1, 2, 3, 4, 5}));
  EXPECT_FALSE(f.list_.is_running());
}

uint32_t timed_out(RunState * /*state*/) { return 0; }

TEST(ApplyAsyncWaitUntilAction, ElapsedTimeoutRunsAfter) {
  Fixture<WaitUntilKind, before_run, after_run, timed_out> f;

  f.list_.play(&f.state_);
  EXPECT_EQ(f.state_.log, (std::vector<int>{1, 2, 3, 4, 5}));
  EXPECT_FALSE(f.list_.is_running());
}

TEST(ApplyAsyncWaitUntilAction, PendingTimeoutKeepsWaiting) {
  Fixture<WaitUntilKind, before_run, after_run, no_timeout_yet> f;

  // play() checks the queue at once with a fresh timestamp
  f.list_.play(&f.state_);
  EXPECT_EQ(f.state_.log, (std::vector<int>{1, 2}));
  EXPECT_TRUE(f.list_.is_running());
}

namespace {
int timeout_calls = 0;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
uint32_t counted_timeout(RunState * /*state*/) {
  timeout_calls++;
  return 1000000;
}
}  // namespace

// The timeout is only evaluated for a wait that is queued, not when the condition already holds
TEST(ApplyAsyncWaitUntilAction, ConditionAlreadyTrueSkipsTheTimeout) {
  Fixture<WaitUntilKind, before_run, after_run, counted_timeout> f;
  f.wait_.condition.ready = true;
  timeout_calls = 0;

  f.list_.play(&f.state_);
  EXPECT_EQ(f.state_.log, (std::vector<int>{1, 2, 3, 4, 5}));
  EXPECT_EQ(timeout_calls, 0);
}

TEST(ApplyAsyncWaitUntilAction, PlainConditionAlreadyTrueSkipsTheTimeout) {
  ReadyCondition condition;
  condition.ready = true;
  WaitUntilAction<RunState *> wait(&condition);
  wait.set_timeout_value(counted_timeout);
  RecordAction next;
  ActionList<RunState *> list;
  list.add_actions({&wait, &next});
  RunState state;
  timeout_calls = 0;

  list.play(&state);
  EXPECT_EQ(state.log, (std::vector<int>{5}));
  EXPECT_EQ(timeout_calls, 0);
}

namespace {
void append_before(const uint8_t &running, std::string &text) { text += 'b'; }
std::string after_saw;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
void append_after(const uint8_t &running, std::string &text) {
  text += 'a';
  after_saw = text;
}
}  // namespace

TEST(ApplyAsyncDelayAction, MutableReferenceArgument) {
  // Like a trigger that passes its data by mutable reference (opentherm before_send)
  static constexpr ApplyDelayEntry<std::string &> ENTRY{{append_before, append_after},
                                                        [](std::string &) -> uint32_t { return 1; }};
  ApplyDelayAction<std::string &> delay(&ENTRY);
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

namespace {
uint32_t append_in_duration(std::string &text) {
  text += 'd';
  return 1;
}

class RecordTextAction : public Action<std::string &> {
 public:
  void play(std::string &text) override { this->seen = text; }
  std::string seen;
};
}  // namespace

// The arguments are captured before the duration is evaluated, so a duration that changes a mutable argument does
// not reach the actions after the delay
TEST(ApplyAsyncDelayAction, DurationDoesNotChangeTheCapturedArguments) {
  static constexpr ApplyDelayEntry<std::string &> ENTRY{{nullptr, nullptr}, append_in_duration};
  ApplyDelayAction<std::string &> delay(&ENTRY);
  RecordTextAction next;
  ActionList<std::string &> list;
  list.add_actions({&delay, &next});
  std::string text = "x";

  list.play(text);
  run_scheduler();
  EXPECT_EQ(next.seen, "x");
  EXPECT_EQ(text, "xd");
}

TEST(ApplyAsyncDelayAction, PlainDurationDoesNotChangeTheCapturedArguments) {
  DelayAction<std::string &> delay;
  delay.set_delay(append_in_duration);
  RecordTextAction next;
  ActionList<std::string &> list;
  list.add_actions({&delay, &next});
  std::string text = "x";

  list.play(text);
  run_scheduler();
  EXPECT_EQ(next.seen, "x");
  EXPECT_EQ(text, "xd");
}

}  // namespace esphome::core::testing
