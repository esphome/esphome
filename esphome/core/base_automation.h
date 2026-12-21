#pragma once

#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/core/defines.h"
#include "esphome/core/preferences.h"
#include "esphome/core/scheduler.h"
#include "esphome/core/application.h"
#include "esphome/core/helpers.h"

#include <array>
#include <list>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

namespace esphome {

template<size_t N, typename... Ts> class AndCondition : public Condition<Ts...> {
 public:
  explicit AndCondition(std::initializer_list<Condition<Ts...> *> conditions) {
    init_array_from(this->conditions_, conditions);
  }
  // Codegen passes each condition as its own argument; a list literal would sit in .rodata (RAM on ESP8266).
  template<typename... Cs>
    requires(sizeof...(Cs) == N)
  explicit AndCondition(Cs *...conditions) : conditions_{conditions...} {}
  bool check(const Ts &...x) override {
    for (auto *condition : this->conditions_) {
      if (!condition->check(x...))
        return false;
    }

    return true;
  }

 protected:
  std::array<Condition<Ts...> *, N> conditions_{};
};

template<size_t N, typename... Ts> class OrCondition : public Condition<Ts...> {
 public:
  explicit OrCondition(std::initializer_list<Condition<Ts...> *> conditions) {
    init_array_from(this->conditions_, conditions);
  }
  // Codegen passes each condition as its own argument; a list literal would sit in .rodata (RAM on ESP8266).
  template<typename... Cs>
    requires(sizeof...(Cs) == N)
  explicit OrCondition(Cs *...conditions) : conditions_{conditions...} {}
  bool check(const Ts &...x) override {
    for (auto *condition : this->conditions_) {
      if (condition->check(x...))
        return true;
    }

    return false;
  }

 protected:
  std::array<Condition<Ts...> *, N> conditions_{};
};

template<typename... Ts> class NotCondition : public Condition<Ts...> {
 public:
  explicit NotCondition(Condition<Ts...> *condition) : condition_(condition) {}
  bool check(const Ts &...x) override { return !this->condition_->check(x...); }

 protected:
  Condition<Ts...> *condition_;
};

template<size_t N, typename... Ts> class XorCondition : public Condition<Ts...> {
 public:
  explicit XorCondition(std::initializer_list<Condition<Ts...> *> conditions) {
    init_array_from(this->conditions_, conditions);
  }
  // Codegen passes each condition as its own argument; a list literal would sit in .rodata (RAM on ESP8266).
  template<typename... Cs>
    requires(sizeof...(Cs) == N)
  explicit XorCondition(Cs *...conditions) : conditions_{conditions...} {}
  bool check(const Ts &...x) override {
    size_t result = 0;
    for (auto *condition : this->conditions_) {
      result += condition->check(x...);
    }

    return result == 1;
  }

 protected:
  std::array<Condition<Ts...> *, N> conditions_{};
};

// A callable larger than one pointer, or mutable, is moved to the heap and never freed;
// create these once at setup.
template<typename... Ts> class LambdaCondition : public Condition<Ts...> {
 public:
  template<typename F>
    requires std::is_invocable_r_v<bool, std::decay_t<F> &, Ts &...>
  explicit LambdaCondition(F &&f) : f_(Callback<bool(Ts...)>::create(std::forward<F>(f))) {}
  bool check(const Ts &...x) override { return this->f_.call(x...); }

 protected:
  Callback<bool(Ts...)> f_;
};

/// Optimized lambda condition for stateless lambdas (no capture).
/// Uses function pointer instead of std::function to reduce memory overhead.
/// Memory: 4 bytes (function pointer on 32-bit) vs 32 bytes (std::function).
template<typename... Ts> class StatelessLambdaCondition : public Condition<Ts...> {
 public:
  explicit StatelessLambdaCondition(bool (*f)(Ts...)) : f_(f) {}
  bool check(const Ts &...x) override { return this->f_(x...); }

 protected:
  bool (*f_)(Ts...);
};

template<typename... Ts> class ForCondition : public Condition<Ts...>, public Component {
 public:
  explicit ForCondition(Condition<> *condition) : condition_(condition) {}

  TEMPLATABLE_VALUE(uint32_t, time);

  void loop() override {
    // Safe to use cached time - only called from Application::loop()
    this->check_internal_(App.get_loop_component_start_time());
  }

  bool check(const Ts &...x) override {
    auto now = millis();
    if (!this->check_internal_(now))
      return false;
    return now - this->last_inactive_ >= this->time_.value(x...);
  }

 protected:
  bool check_internal_(uint32_t now) {
    bool cond = this->condition_->check();
    if (!cond)
      this->last_inactive_ = now;
    return cond;
  }

  Condition<> *condition_;
  uint32_t last_inactive_{0};
};

/// Component whose setup priority is the float with bit pattern PRIORITY_BITS, since GCC 10 (ESP8266)
/// has no float template parameters. Templated on the priority only, so each priority has one copy.
template<uint32_t PRIORITY_BITS> class PriorityComponent : public Component {
 public:
  float get_setup_priority() const override { return bit_cast<float>(PRIORITY_BITS); }
};

/// Bit pattern of setup_priority::DATA (600.0f), the Component default.
static constexpr uint32_t SETUP_PRIORITY_DATA_BITS = 0x44160000;
// bit_cast is constexpr only where std::bit_cast exists, which GCC 10 (ESP8266) lacks
#if __cpp_lib_bit_cast >= 201806
static_assert(bit_cast<uint32_t>(setup_priority::DATA) == SETUP_PRIORITY_DATA_BITS);
#endif

/// The default priority needs no override.
template<> class PriorityComponent<SETUP_PRIORITY_DATA_BITS> : public Component {};

/// Calls Fn from setup(), for on_boot.
template<auto Fn, uint32_t PRIORITY_BITS> class StartupCallback final : public PriorityComponent<PRIORITY_BITS> {
 public:
  void setup() override { Fn(); }
};

/// Calls Fn from on_shutdown(), for on_shutdown.
template<auto Fn, uint32_t PRIORITY_BITS> class ShutdownCallback final : public PriorityComponent<PRIORITY_BITS> {
 public:
  void on_shutdown() override { Fn(); }
};

/// Calls Fn from loop(), for on_loop.
template<auto Fn> class LoopCallback final : public Component {
 public:
  void loop() override { Fn(); }
};

#ifdef ESPHOME_PROJECT_NAME
/// Stores the project version; runs Fn from setup() with the stored one when it was lower.
template<auto Fn> class ProjectUpdateCallback final : public Component {
 public:
  void setup() override {
    uint32_t hash = fnv1_hash(ESPHOME_PROJECT_NAME);
    ESPPreferenceObject pref = global_preferences->make_preference<char[30]>(hash, true);
    char previous_version[30];
    char current_version[30] = ESPHOME_PROJECT_VERSION_30;
    if (pref.load(&previous_version) && strcmp(previous_version, current_version) < 0)
      Fn(previous_version);
    pref.save(&current_version);
    global_preferences->sync();
  }
  float get_setup_priority() const override { return setup_priority::PROCESSOR; }
};
#endif

/// Schedules the rest of a delay's run; one copy for every argument list. skip_cancel lets parallel runs of the
/// same delay coexist (issue #10264), which can accumulate delays if scripts are triggered faster than they finish.
inline void __attribute__((noinline)) delay_action_schedule(const void *action, uint32_t delay, bool skip_cancel,
                                                            SchedulerCallback &&f) {
  // The owner is the running script (if any), so the blocking warning can name it; it propagates across
  // chained delays. Read after the delay is evaluated, so it is not held across that call.
  App.scheduler.set_timer_common_(/* owner= */ App.get_current_source(), Scheduler::SchedulerItem::TIMEOUT,
                                  Scheduler::NameType::SELF_POINTER, /* key= */ Scheduler::name_key(action), delay,
                                  std::move(f), skip_cancel);
}

/// A before or after run of an ApplyAsyncAction in progress; stopping the action clears `running`. num_running_
/// can't serve, as a restart inside the run sets it again.
struct AsyncActionRun {
  uint8_t running;
  const void *owner;
  AsyncActionRun *prev;
};
/// Runs in progress, innermost first; one pointer for all actions, as automations run only on the main loop.
inline AsyncActionRun *async_action_runs{nullptr};  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

/// Marks the runs in progress of `action` as stopped; one copy for all.
inline void __attribute__((noinline)) async_action_stop_runs(const void *action) {
  for (AsyncActionRun *run = async_action_runs; run != nullptr; run = run->prev) {
    if (run->owner == action)
      run->running = 0;
  }
}

/// The code of a delay, without its duration: DelayAction and ApplyDelayAction each give it as `wait_value_(x...)`.
template<typename... Ts> class DelayActionBase : public Action<Ts...> {
 public:
  void play(const Ts &...x) override { /* ignore - see play_complex */ }

  void stop() override { App.scheduler.cancel_timeout(this); }

 protected:
  /// Starts the delay `self->wait_value_(x...)`, then calls `self->resume_(x...)`. Always inline: one call site per
  /// Self.
  template<class Self> void ESPHOME_ALWAYS_INLINE wait_(Self *self, const Ts &...x) {
    // Arguments are captured by value, as the original references may be gone when the delay ends. `mutable`
    // passes copies of non-const reference args (e.g. std::string&) to resume_(const Ts&...) as lvalues. Captured
    // before the duration is evaluated, so a duration lambda that changes a mutable argument does not reach them.
    // The timer's key is this action, so the scheduler passes it back and the capture is only the arguments.
    SchedulerCallback f([x...](SchedulerCallback::Key key) mutable {
      auto *base = reinterpret_cast<DelayActionBase *>(key.value);  // NOLINT(performance-no-int-to-ptr)
      static_cast<Self *>(base)->resume_(x...);
    });
    const uint32_t delay = self->wait_value_(x...);
    this->schedule_(std::move(f), delay);
  }
  /// Where a plain delay resumes: the rest of the list.
  void resume_(const Ts &...x) { this->play_next_(x...); }

 private:
  /// Schedules `f` after `delay` ms; parallel runs (num_running_ > 1) keep each other's timers. Not templated on
  /// the resume, so a plain and a merged delay with the same arguments share it.
  void schedule_(SchedulerCallback &&f, uint32_t delay) {
    delay_action_schedule(this, delay, this->num_running_ > 1, std::move(f));
  }
};

template<typename... Ts> class DelayAction : public DelayActionBase<Ts...> {
 public:
  // User provided, not "= default": `new(p) DelayAction()` would zero-fill .bss that is already zero.
  // constexpr and noexcept keep the rest of the implicit constructor's contract.
  constexpr explicit DelayAction() noexcept {}

  TEMPLATABLE_VALUE(uint32_t, delay)

  void play_complex(const Ts &...x) override {
    this->num_running_++;
    this->wait_(this, x...);
  }

 protected:
  friend DelayActionBase<Ts...>;
  uint32_t wait_value_(const Ts &...x) const { return this->delay_.value(x...); }
};

/// Marks a queued Base for ApplyAsyncAction, whatever its argument list, so a fold with other Ts fails to compile.
struct QueuedAsyncActionTag {};

/// The base of an async action that queues its waits and continues them from loop(). The derived class's loop() turns
/// itself off once nothing is queued, so this base needs no setup().
template<typename... Ts> class QueuedAsyncAction : public Action<Ts...>, public Component, public QueuedAsyncActionTag {
 public:
  void play(const Ts &...x) override { /* ignore - see play_complex */ }

 protected:
  /// Where a queued wait continues; ApplyAsyncAction runs its After first. Virtual, as the queue is processed
  /// from loop().
  virtual void resume(const Ts &...x) { this->play_next_(x...); }
};

/// The functions of an ApplyAsyncAction class, so the shared code needs no per-class copies.
template<typename... Ts> struct ApplyAsyncFns {
  void (*before)(const uint8_t &, const Ts &...);
  void (*after)(const uint8_t &, const Ts &...);
};

/// Starts a run of `owner` in `run`; one copy for all.
inline void __attribute__((noinline)) async_action_run_begin(AsyncActionRun *run, const void *owner) {
  run->running = 1;
  run->owner = owner;
  run->prev = async_action_runs;
  async_action_runs = run;
}
/// Ends `run`; returns false if its owner was stopped during it. One copy for all.
inline bool __attribute__((noinline)) async_action_run_end(AsyncActionRun *run) {
  async_action_runs = run->prev;
  return run->running != 0;
}

/// Runs `fn` as a run of `owner`; returns false if `owner` was stopped during it.
template<typename... Ts>
bool async_action_run(const void *owner, void (*fn)(const uint8_t &, const Ts &...), const Ts &...x) {
  AsyncActionRun run;
  async_action_run_begin(&run, owner);
  fn(run.running, x...);
  return async_action_run_end(&run);
}

/// The data and the After run of a fold: `entry_`, a PROGMEM Entry that starts with ApplyAsyncFns and gives the Base's
/// own constant as `value(x...)` (a delay's duration), in place of the Base's member that holds it.
template<class Base, class Entry, typename... Ts> class ApplyAsyncActionData : public Base {
 protected:
  template<typename... A> explicit ApplyAsyncActionData(const Entry *entry, A... a) : Base(a...), entry_(entry) {}

  /// The Base's constant, read from the entry.
  auto wait_value_(const Ts &...x) const { return this->entry_->value(x...); }

  /// Runs After, then the rest of the list.
  void resume_after_(const Ts &...x) {
    if (this->num_running_ == 0)
      return;
    if (this->entry_->after == nullptr || async_action_run<Ts...>(this, this->entry_->after, x...))
      this->play_next_(x...);
  }

  const Entry *entry_;
};

/// How a fold continues when its wait ends. A Base like DelayAction calls `self->resume_(x...)` statically.
template<class Base, class Entry, bool Queued, typename... Ts>
class ApplyAsyncResume : public ApplyAsyncActionData<Base, Entry, Ts...> {
 protected:
  using ApplyAsyncActionData<Base, Entry, Ts...>::ApplyAsyncActionData;
  void resume_(const Ts &...x) { this->resume_after_(x...); }
};

/// A queued Base (QueuedAsyncAction) continues through its virtual resume(), which this overrides.
template<class Base, class Entry, typename... Ts>
class ApplyAsyncResume<Base, Entry, true, Ts...> : public ApplyAsyncActionData<Base, Entry, Ts...> {
 protected:
  using ApplyAsyncActionData<Base, Entry, Ts...>::ApplyAsyncActionData;
  void resume(const Ts &...x) override { this->resume_after_(x...); }
};

/// A fold around a Base: the runs before and after its wait, read from a flash entry. Base's `wait_(self, x...)` starts
/// the wait and then continues the run (see ApplyAsyncResume). Not final: a Base that needs its constant in loop()
/// (script.wait) adds a loop() that reads it from the entry.
template<class Base, class Entry, typename... Ts>
class ApplyAsyncAction : public ApplyAsyncResume<Base, Entry, std::is_base_of_v<QueuedAsyncActionTag, Base>, Ts...> {
 public:
  template<typename... A>
  explicit ApplyAsyncAction(const Entry *entry, A... a)
      : ApplyAsyncResume<Base, Entry, std::is_base_of_v<QueuedAsyncActionTag, Base>, Ts...>(entry, a...) {}

  void play_complex(const Ts &...x) override {
    this->num_running_++;
    if (this->entry_->before != nullptr && !async_action_run<Ts...>(this, this->entry_->before, x...))
      return;
    this->wait_(this, x...);
  }

  void stop() override {
    async_action_stop_runs(this);
    Base::stop();
  }

 protected:
  friend Base;
};

/// A fold's runs and its delay, in flash.
template<typename... Ts> struct ApplyDelayEntry : ApplyAsyncFns<Ts...> {
  // Not `delay`: LibreTiny defines a delay() macro
  uint32_t (*duration)(Ts...);
  uint32_t value(const Ts &...x) const { return this->duration(x...); }
};

/// A delay with the merged runs before and after it (nullptr for a side without one). A stop during Before skips the
/// delay; a stop during After skips the rest of the list.
template<typename... Ts>
using ApplyDelayAction = ApplyAsyncAction<DelayActionBase<Ts...>, ApplyDelayEntry<Ts...>, Ts...>;

// A callable larger than one pointer, or mutable, is moved to the heap and never freed;
// create these once at setup.
template<typename... Ts> class LambdaAction : public Action<Ts...> {
 public:
  template<typename F>
    requires std::is_invocable_v<std::decay_t<F> &, Ts &...>
  explicit LambdaAction(F &&f) : f_(Callback<void(Ts...)>::create(std::forward<F>(f))) {}

  void play(const Ts &...x) override { this->f_.call(x...); }

 protected:
  Callback<void(Ts...)> f_;
};

/// Optimized lambda action for stateless lambdas (no capture).
/// Uses function pointer instead of std::function to reduce memory overhead.
/// Memory: 4 bytes (function pointer on 32-bit) vs 32 bytes (std::function).
template<typename... Ts> class StatelessLambdaAction : public Action<Ts...> {
 public:
  explicit StatelessLambdaAction(void (*f)(Ts...)) : f_(f) {}

  void play(const Ts &...x) override { this->f_(x...); }

 protected:
  void (*f_)(Ts...);
};

/// Runs one codegen-generated function that has the parent and every field baked in. The
/// function is a template argument, so play() calls it directly and the object is just the
/// Action base. Args pass by const reference so a std::string arg is never copied;
/// StatelessLambdaAction keeps by-value parameters because user `lambda:` code owns them.
template<auto Fn, typename... Ts> class ApplyAction final : public Action<Ts...> {
 public:
  void play(const Ts &...x) override { Fn(x...); }
};

/// Runs several adjacent actions merged by codegen into one generated function. The function
/// reads num_running_ between actions: a stop during one action zeroes it, and the rest must not run.
template<auto Fn, typename... Ts> class ApplyRunAction final : public Action<Ts...> {
 public:
  void play(const Ts &...x) override {
    // Any other type would bind the function's const int & to a temporary that never sees a stop
    static_assert(std::is_same_v<decltype(this->num_running_), int>);
    Fn(this->num_running_, x...);
  }
};

/// Condition counterpart of ApplyAction: one codegen-generated predicate with the parent baked in.
template<auto Fn, typename... Ts> class ApplyCondition final : public Condition<Ts...> {
 public:
  bool check(const Ts &...x) override { return Fn(x...); }
};

template<bool HasElse, typename... Ts> class IfAction : public Action<Ts...> {
 public:
  explicit IfAction(Condition<Ts...> *condition) : condition_(condition) {}

  // Precondition: build each branch either with one add_then/add_else call, or with
  // add_then_action/add_else_action calls followed by one finish_then/finish_else, never both.
  // set_owner() closes the list; appending after it is a codegen bug.
  void add_then(const std::initializer_list<Action<Ts...> *> &actions) {
    this->then_.add_actions(actions);
    this->then_.set_owner(this);
  }

  void add_else(const std::initializer_list<Action<Ts...> *> &actions)
    requires(HasElse)
  {
    this->else_.add_actions(actions);
    this->else_.set_owner(this);
  }

  // Codegen appends branch actions one at a time, then finishes each branch once; a list literal
  // would be a constant array in .rodata, which is RAM on ESP8266.
  void add_then_action(Action<Ts...> *action) { this->then_.add_action(action); }
  void finish_then() { this->then_.set_owner(this); }
  void add_else_action(Action<Ts...> *action)
    requires(HasElse)
  {
    this->else_.add_action(action);
  }
  void finish_else()
    requires(HasElse)
  {
    this->else_.set_owner(this);
  }

  void play_complex(const Ts &...x) final {
    this->num_running_++;
    // The condition may stop this automation (e.g. script.stop in a lambda)
    if (this->condition_->check(x...)) {
      if (!this->then_.empty() && this->num_running_ > 0) {
        this->then_.play(x...);
        return;
      }
    } else if constexpr (HasElse) {
      if (!this->else_.empty() && this->num_running_ > 0) {
        this->else_.play(x...);
        return;
      }
    }
    this->play_next_(x...);
  }

  // Branch-end resume hook
  void play(const Ts &...x) override { this->play_next_(x...); }

  void stop() override {
    this->then_.stop();
    if constexpr (HasElse) {
      this->else_.stop();
    }
  }

 protected:
  Condition<Ts...> *condition_;
  ActionList<Ts...> then_;
  struct NoElse {};
  [[no_unique_address]] std::conditional_t<HasElse, ActionList<Ts...>, NoElse> else_;
};

template<typename... Ts> class WhileAction : public Action<Ts...> {
 public:
  WhileAction(Condition<Ts...> *condition) : condition_(condition) {}

  // Precondition: use either add_then or add_then_action plus one finish_then, never both
  // (see IfAction::add_then).
  void add_then(const std::initializer_list<Action<Ts...> *> &actions) {
    this->then_.add_actions(actions);
    this->then_.set_owner(this);
  }
  void add_then_action(Action<Ts...> *action) { this->then_.add_action(action); }
  void finish_then() { this->then_.set_owner(this); }

  void play_complex(const Ts &...x) final {
    this->num_running_++;
    // Initial condition check
    if (!this->condition_->check(x...)) {
      // If new condition check failed, stop loop if running
      this->then_.stop();
      this->play_next_(x...);
      return;
    }

    // The condition may have stopped this automation
    if (this->num_running_ == 0)
      return;
    // An empty body cannot resume the loop
    if (this->then_.empty()) {
      this->play_next_(x...);
      return;
    }
    this->then_.play(x...);
  }

  // Branch-end resume hook: loop again or continue
  void play(const Ts &...x) override {
    // The condition may stop this automation
    if (this->num_running_ > 0 && this->condition_->check(x...) && this->num_running_ > 0) {
      this->then_.play(x...);
    } else {
      this->play_next_(x...);
    }
  }

  void stop() override { this->then_.stop(); }

 protected:
  Condition<Ts...> *condition_;
  ActionList<Ts...> then_;
};

// Forward declaration for RepeatLoopContinuation
template<typename... Ts> class RepeatAction;

/// Loop continuation for RepeatAction that increments iteration and repeats or continues.
/// Repeat keeps a continuation: its body takes an extra uint32_t, so it cannot be tagged.
template<typename... Ts> class RepeatLoopContinuation : public Action<uint32_t, Ts...> {
 public:
  explicit RepeatLoopContinuation(RepeatAction<Ts...> *parent) : parent_(parent) {}

  void play(const uint32_t &iteration, const Ts &...x) override;

 protected:
  RepeatAction<Ts...> *parent_;
};

template<typename... Ts> class RepeatAction : public Action<Ts...> {
 public:
  TEMPLATABLE_VALUE(uint32_t, count)

  // Precondition: use either add_then or add_then_action plus one finish_then, never both
  // (see IfAction::add_then); appending the continuation twice forms a self-loop.
  void add_then(const std::initializer_list<Action<uint32_t, Ts...> *> &actions) {
    this->then_.add_actions(actions);
    this->then_.add_action(&this->loop_continuation_);
  }
  void add_then_action(Action<uint32_t, Ts...> *action) { this->then_.add_action(action); }
  void finish_then() { this->then_.add_action(&this->loop_continuation_); }

  friend class RepeatLoopContinuation<Ts...>;

  void play_complex(const Ts &...x) override {
    this->num_running_++;
    if (this->count_.value(x...) > 0) {
      this->then_.play(0, x...);
    } else {
      this->play_next_(x...);
    }
  }

  void play(const Ts &...x) override { /* ignore - see play_complex */ }

  void stop() override { this->then_.stop(); }

 protected:
  ActionList<uint32_t, Ts...> then_;
  RepeatLoopContinuation<Ts...> loop_continuation_{this};
};

// Implementation of RepeatLoopContinuation::play
template<typename... Ts> void RepeatLoopContinuation<Ts...>::play(const uint32_t &iteration, const Ts &...x) {
  uint32_t next_iteration = iteration + 1;
  if (next_iteration >= this->parent_->count_.value(x...)) {
    this->parent_->play_next_(x...);
  } else {
    this->parent_->then_.play(next_iteration, x...);
  }
}

/** Wait until a condition is true to continue execution.
 *
 * Uses queue-based storage to safely handle concurrent executions.
 * While concurrent execution from the same trigger is uncommon, it's possible
 * (e.g., rapid button presses, high-frequency sensor updates), so we use
 * queue-based storage for correctness.
 */
template<typename... Ts> class WaitUntilActionBase : public QueuedAsyncAction<Ts...> {
 public:
  explicit WaitUntilActionBase(Condition<Ts...> *condition) : condition_(condition) {}

  void loop() override {
    // Safe to use cached time - only called from Application::loop(). Also turns the loop off on its first pass when
    // nothing is waiting, so no setup() is needed.
    if (this->num_running_ == 0 || !this->process_queue_(App.get_loop_component_start_time())) {
      // If queue is now empty, disable loop until next play_complex
      this->disable_loop();
    }
  }

  void stop() override {
    this->var_queue_.clear();
    // Tell any process_queue_() call further down the stack that the items it is
    // still holding were cancelled
    this->stop_generation_++;
    this->disable_loop();
  }

  // Plain sentinel instead of optional<uint32_t> keeps each queued wait 4 bytes smaller
  static constexpr uint32_t NO_TIMEOUT = UINT32_MAX;

 protected:
  /// Continues at once if the condition holds, else queues the wait with the timeout `self->wait_value_(x...)`, which
  /// is only evaluated when the wait is queued. The wait starts before the timeout is evaluated, so the time that
  /// takes counts toward it.
  template<class Self> void ESPHOME_ALWAYS_INLINE wait_(Self *self, const Ts &...x) {
    if (this->continue_if_ready_(x...))
      return;
    const uint32_t now = millis();
    const uint32_t timeout = self->wait_value_(x...);
    this->queue_wait_(now, timeout, x...);
  }

  /// Continues the run through resume() if the condition already holds; returns whether it did.
  bool continue_if_ready_(const Ts &...x) {
    if (!this->condition_->check(x...))
      return false;
    if (this->num_running_ > 0) {
      this->resume(x...);
    }
    return true;
  }

  /// Queues the wait, started at `now`; the run continues through resume() from loop().
  void queue_wait_(uint32_t now, uint32_t timeout, const Ts &...x) {
    // Store for later processing
    this->var_queue_.emplace_back(now, timeout, x...);

    // Do immediate check with fresh timestamp - don't call loop() synchronously!
    // Let the event loop call it to avoid reentrancy issues
    if (this->process_queue_(now)) {
      // Only enable loop if we still have pending items
      this->enable_loop();
    }
  }

  struct QueueItem {
    QueueItem(uint32_t start, uint32_t timeout, const Ts &...x) : start(start), timeout(timeout), args(x...) {}
    uint32_t start;
    uint32_t timeout;
    std::tuple<stored_trigger_arg_t<Ts>...> args;
  };

  // Helper: Process queue, triggering completed items and removing them
  // Returns true if queue still has pending items
  bool process_queue_(uint32_t now) {
    // Completed items run the rest of the action chain synchronously, and that chain
    // can re-enter this same action (e.g. a script with mode: restart that executes
    // itself) and add to or clear var_queue_. Iterating the member list directly would
    // then corrupt it, so move it aside and iterate a local list instead.
    std::list<QueueItem> queue;
    queue.swap(this->var_queue_);
    std::list<QueueItem> pending;
    while (!queue.empty()) {
      auto it = queue.begin();
      auto start = it->start;
      auto timeout = it->timeout;

      // Check if timeout has expired
      auto expired = timeout != NO_TIMEOUT && (now - start) >= timeout;

      // Keep waiting if not expired and condition not met
      if (!expired && !std::apply([this](auto &...args) { return this->condition_->check(args...); }, it->args)) {
        pending.splice(pending.end(), queue, it);
        continue;
      }

      // Condition met or timed out - trigger the next action. Keep the item in a local
      // holder so its arguments stay valid while the chain runs, without any nested
      // process_queue_() call being able to see (and fire) it again.
      std::list<QueueItem> completed;
      completed.splice(completed.begin(), queue, it);
      uint8_t generation = this->stop_generation_;
      std::apply([this](auto &...args) { this->resume(args...); }, completed.front().args);
      if (generation != this->stop_generation_) {
        // stop() ran inside the chain - the items still held locally were cancelled
        pending.clear();
        break;
      }
    }

    // Re-entrant continuations may have enqueued new waits into var_queue_; put the
    // older still-waiting items back in front of them to keep FIFO firing order
    this->var_queue_.splice(this->var_queue_.begin(), pending);

    return !this->var_queue_.empty();
  }

  Condition<Ts...> *condition_;
  std::list<QueueItem> var_queue_{};
  // Bumped by stop() so process_queue_() can detect a stop from inside play_next_()
  uint8_t stop_generation_{0};
};

template<typename... Ts> class WaitUntilAction : public WaitUntilActionBase<Ts...> {
 public:
  WaitUntilAction(Condition<Ts...> *condition) : WaitUntilActionBase<Ts...>(condition) {}

  TEMPLATABLE_VALUE(uint32_t, timeout_value)

  void play_complex(const Ts &...x) override {
    this->num_running_++;
    this->wait_(this, x...);
  }

 protected:
  friend WaitUntilActionBase<Ts...>;
  uint32_t wait_value_(const Ts &...x) const { return this->timeout_value_.value_or(x..., this->NO_TIMEOUT); }
};

/// A fold's runs and its timeout (nullptr for none), in flash.
template<typename... Ts> struct ApplyWaitUntilEntry : ApplyAsyncFns<Ts...> {
  uint32_t (*timeout)(Ts...);
  uint32_t value(const Ts &...x) const {
    return this->timeout != nullptr ? this->timeout(x...) : WaitUntilActionBase<Ts...>::NO_TIMEOUT;
  }
};

/// A wait_until with the merged runs before and after it.
template<typename... Ts>
using ApplyWaitUntilAction = ApplyAsyncAction<WaitUntilActionBase<Ts...>, ApplyWaitUntilEntry<Ts...>, Ts...>;

}  // namespace esphome
