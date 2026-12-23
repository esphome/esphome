#pragma once

#include <list>
#include <memory>
#include <tuple>
#include <type_traits>
#include "esphome/core/application.h"
#include "esphome/core/automation.h"
#include "esphome/core/base_automation.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/progmem.h"

namespace esphome::script {

class ScriptLogger {
 protected:
  void esp_logw_(int line, ProgmemStr format, const char *param) {
    esp_log_(ESPHOME_LOG_LEVEL_WARN, line, format, param);
  }
  void esp_logd_(int line, ProgmemStr format, const char *param) {
    esp_log_(ESPHOME_LOG_LEVEL_DEBUG, line, format, param);
  }
  void esp_log_(int level, int line, ProgmemStr format, const char *param);
};

/// The abstract base class for all script types.
template<typename... Ts> class Script : public ScriptLogger, public Trigger<Ts...> {
 public:
  /** Execute a new instance of this script.
   *
   * The behavior of this function when a script is already running is defined by the subtypes
   */
  virtual void execute(Ts...) = 0;
  /// Check if any instance of this script is currently running.
  virtual bool is_running() { return this->is_action_running(); }
#ifdef USE_SCRIPT_ON_STOP
  /// Stop all instances of this script. Fires the on_stop trigger once if any instance was running.
  virtual void stop() {
    if (this->is_action_running())
      this->stop_running_();
  }

  void set_on_stop(void (*callback)()) { this->on_stop_ = callback; }
#else
  /// Stop all instances of this script.
  virtual void stop() { this->stop_action(); }
#endif

  // Internal function to give scripts readable names.
  void set_name(const LogString *name) { name_ = name; }

 protected:
  // Run the action chain with this script's name published as the current source (RAII save/restore,
  // so nesting composes), so deferred work inside the script is attributed to it in blocking
  // warnings. Force-inlined to fold into the always-inlined trigger chain (no extra stack frame).
  inline void run_actions_(const Ts &...x) ESPHOME_ALWAYS_INLINE {
    ScopedSourceGuard source_guard{this->name_};
    this->trigger(x...);
  }

  // Stop the running actions early and fire the on_stop trigger.
  void stop_running_() {
    this->stop_action();
#ifdef USE_SCRIPT_ON_STOP
    if (this->on_stop_ != nullptr)
      this->on_stop_();
#endif
  }

  const LogString *name_{nullptr};
#ifdef USE_SCRIPT_ON_STOP
  void (*on_stop_)(){nullptr};
#endif
};

/** A script type for which only a single instance at a time is allowed.
 *
 * If a new instance is executed while the previous one hasn't finished yet,
 * a warning is printed and the new instance is discarded.
 */
template<typename... Ts> class SingleScript : public Script<Ts...> {
 public:
  void execute(Ts... x) override {
    if (this->is_action_running()) {
      this->esp_logw_(__LINE__, ESPHOME_LOG_FORMAT("Script '%s' is already running! (mode: single)"),
                      LOG_STR_ARG(this->name_));
      return;
    }

    this->run_actions_(x...);
  }
};

/** A script type that restarts scripts from the beginning when a new instance is started.
 *
 * If a new instance is started but another one is already running, the existing
 * script is stopped and the new instance starts from the beginning.
 */
template<typename... Ts> class RestartScript : public Script<Ts...> {
 public:
  void execute(Ts... x) override {
    if (this->is_action_running()) {
      this->esp_logd_(__LINE__, ESPHOME_LOG_FORMAT("Script '%s' restarting (mode: restart)"), LOG_STR_ARG(this->name_));
      this->stop_running_();
#ifdef USE_SCRIPT_ON_STOP
      // on_stop may have executed this script again; only the newest run may continue
      if (this->is_action_running())
        this->stop_action();
#endif
    }

    this->run_actions_(x...);
  }
};

/** A script type that queues new instances that are created.
 *
 * Only one instance of the script can be active at a time.
 *
 * Ring buffer implementation:
 * - num_queued_ tracks the number of queued (waiting) instances, NOT including the currently running one
 * - queue_.front points to the next item to execute (read position)
 * - Buffer size is max_runs_ - 1 (max total instances minus the running one)
 * - Write position is calculated as: (queue_.front + num_queued_) % (max_runs_ - 1)
 * - When an item finishes, queue_.front advances: (queue_.front + 1) % (max_runs_ - 1)
 * - First execute() runs immediately without queuing (num_queued_ stays 0)
 * - Subsequent executes while running are queued starting at position 0
 * - Maximum total instances = max_runs_ (includes 1 running + (max_runs_ - 1) queued)
 * - A script without parameters stores nothing per queued run: num_queued_ is its whole queue
 */
template<typename... Ts> class QueueingScript : public Script<Ts...>, public Component {
 public:
  void execute(Ts... x) override {
    if (this->is_running()) {
      // num_queued_ is the number of *queued* instances (waiting, not including currently running)
      // max_runs_ is the maximum *total* instances (running + queued)
      // So we reject when num_queued_ + 1 >= max_runs_ (queued + running >= max)
      if (this->num_queued_ + 1 >= this->max_runs_) {
        this->esp_logw_(__LINE__, ESPHOME_LOG_FORMAT("Script '%s' max instances (running + queued) reached!"),
                        LOG_STR_ARG(this->name_));
        return;
      }

      this->esp_logd_(__LINE__, ESPHOME_LOG_FORMAT("Script '%s' queueing new instance (mode: queued)"),
                      LOG_STR_ARG(this->name_));
      if constexpr (HAS_ARGS) {
        // Initialize queue on first queued item (after capacity check)
        this->lazy_init_queue_();
        // Ring buffer: write to (front + num_queued_) % queue_capacity
        const size_t queue_capacity = static_cast<size_t>(this->max_runs_ - 1);
        size_t write_pos = (this->queue_.front + this->num_queued_) % queue_capacity;
        this->queue_.slots[write_pos] = std::make_unique<std::tuple<Ts...>>(x...);
      }
      this->num_queued_++;
      // Enable loop now that there is something to dequeue - don't call loop()
      // synchronously! Let the event loop call it to avoid reentrancy issues
      this->enable_loop();
      return;
    }

    this->run_actions_(x...);
    // Check if the trigger was immediate and we can continue right away.
    this->loop();
  }

  void stop() override {
#ifdef USE_SCRIPT_ON_STOP
    const bool stopping = this->is_running();
#endif
    if constexpr (HAS_ARGS) {
      // Clear all queued items to free memory immediately
      this->queue_.slots.reset();
      this->queue_.front = 0;
    }
    this->num_queued_ = 0;
#ifdef USE_SCRIPT_ON_STOP
    if (stopping)
      this->stop_running_();
#else
    Script<Ts...>::stop();
#endif
  }

  void loop() override {
    if (this->num_queued_ != 0 && !this->is_action_running()) {
      this->num_queued_--;
      if constexpr (HAS_ARGS) {
        // Dequeue: move tuple out (frees slot), advance read position
        const size_t queue_capacity = static_cast<size_t>(this->max_runs_ - 1);
        auto tuple_ptr = std::move(this->queue_.slots[this->queue_.front]);
        this->queue_.front = (this->queue_.front + 1) % queue_capacity;
        this->trigger_tuple_(*tuple_ptr, std::make_index_sequence<sizeof...(Ts)>{});
      } else {
        this->run_actions_();
      }
    }
    if (this->num_queued_ == 0 && !this->is_idle()) {
      // Queue is now empty - disable loop until the next execute() queues an
      // instance. The inline is_idle() check skips the out-of-line call when
      // the loop is already disabled (execute() calls loop() synchronously).
      // This can run before this component's setup() (execute() from on_boot),
      // which leaves the state machine in LOOP_DONE and skips call_setup();
      // this class therefore must not rely on a setup() override.
      this->disable_loop();
    }
  }

  // A queued run starts only on the next loop(); count it so script.wait and is_running see no gap
  bool is_running() final { return this->is_action_running() || this->num_queued_ != 0; }

  void set_max_runs(int max_runs) { max_runs_ = max_runs; }

 protected:
  // Lazy init queue on first use - avoids setup() ordering issues and saves memory
  // if script is never executed during this boot cycle
  inline void lazy_init_queue_() {
    if (!this->queue_.slots) {
      // Allocate array of max_runs_ - 1 slots for queued items (running item is separate)
      // unique_ptr array is zero-initialized, so all slots start as nullptr
      this->queue_.slots = std::make_unique<std::unique_ptr<std::tuple<Ts...>>[]>(this->max_runs_ - 1);
    }
  }

  template<size_t... S> void trigger_tuple_(const std::tuple<Ts...> &tuple, std::index_sequence<S...> /*unused*/) {
    this->run_actions_(std::get<S>(tuple)...);
  }

  static constexpr bool HAS_ARGS = sizeof...(Ts) != 0;
  struct ArgQueue {
    size_t front = 0;                                             // Ring buffer read position (next item to execute)
    std::unique_ptr<std::unique_ptr<std::tuple<Ts...>>[]> slots;  // Ring buffer of queued parameters
  };
  struct NoArgQueue {};

  int num_queued_ = 0;  // Number of queued instances (not including currently running)
  int max_runs_ = 0;    // Maximum total instances (running + queued)
  [[no_unique_address]] std::conditional_t<HAS_ARGS, ArgQueue, NoArgQueue> queue_;
};

/** A script type that executes new instances in parallel.
 *
 * If a new instance is started while previous ones haven't finished yet,
 * the new one is executed in parallel to the other instances.
 */
template<typename... Ts> class ParallelScript : public Script<Ts...> {
 public:
  void execute(Ts... x) override {
    if (this->max_runs_ != 0 && this->automation_parent_->num_running() >= this->max_runs_) {
      this->esp_logw_(__LINE__, ESPHOME_LOG_FORMAT("Script '%s' maximum number of parallel runs exceeded!"),
                      LOG_STR_ARG(this->name_));
      return;
    }
    this->run_actions_(x...);
  }
  void set_max_runs(int max_runs) { max_runs_ = max_runs; }

 protected:
  int max_runs_ = 0;
};

/** Wait for a script to finish before continuing.
 *
 * Uses queue-based storage to safely handle concurrent executions.
 * While concurrent execution from the same trigger is uncommon, it's possible
 * (e.g., rapid button presses, high-frequency sensor updates), so we use
 * queue-based storage for correctness.
 */
/// The code of a script.wait, without its script: ScriptWaitAction and ApplyScriptWaitAction each give it as
/// `wait_value_(x...)` and pass it to loop_for_().
template<class C, typename... Ts> class ScriptWaitActionBase : public QueuedAsyncAction<Ts...> {
 public:
  void stop() override {
    this->param_queue_.clear();
    this->disable_loop();
  }

 protected:
  /// Continues at once if the script `self->wait_value_(x...)` is not running, else queues the wait; the run
  /// continues through resume().
  template<class Self> void ESPHOME_ALWAYS_INLINE wait_(Self *self, const Ts &...x) {
    this->wait_for_(self->wait_value_(x...), x...);
  }

  void wait_for_(C *script, const Ts &...x) {
    // Check if we can continue immediately.
    if (!script->is_running()) {
      this->resume(x...);
      return;
    }

    // Store parameters for later execution
    this->param_queue_.emplace_back(x...);
    // Enable loop now that we have work to do - don't call loop() synchronously!
    // Let the event loop call it to avoid reentrancy issues
    this->enable_loop();
  }

  /// The body of loop(), for the script the derived class holds.
  void loop_for_(C *script) {
    if (this->num_running_ == 0) {
      // Nothing left to wait for, e.g. once the last queued item has run
      this->disable_loop();
      return;
    }

    if (script->is_running())
      return;

    // Only process ONE queued item per loop iteration
    // Processing all items in a while loop causes infinite loops because
    // play_next_() can trigger more items to be queued
    if (!this->param_queue_.empty()) {
      // Take the item out first: the chain may call stop(), which clears the queue
      auto params = std::move(this->param_queue_.front());
      this->param_queue_.pop_front();
      std::apply([this](auto &...args) { this->resume(args...); }, params);
    } else {
      // Queue is now empty - disable loop until next play_complex
      this->disable_loop();
    }
  }

  std::list<std::tuple<stored_trigger_arg_t<Ts>...>> param_queue_;
};

template<class C, typename... Ts> class ScriptWaitAction : public ScriptWaitActionBase<C, Ts...> {
 public:
  ScriptWaitAction(C *script) : script_(script) {}

  void play_complex(const Ts &...x) override {
    this->num_running_++;
    this->wait_(this, x...);
  }

  void loop() override { this->loop_for_(this->script_); }

 protected:
  friend ScriptWaitActionBase<C, Ts...>;
  void resume(const Ts &...x) override { this->play_next_(x...); }
  C *wait_value_(const Ts &...x) const { return this->script_; }

  C *script_;
};

/// A fold's runs and its script, in flash.
template<class C, typename... Ts> struct ApplyScriptWaitEntry : ApplyAsyncFns<Ts...> {
  C *script;
  C *value(const Ts &...x) const { return this->script; }
};

/// A script.wait with the merged runs before and after it; its script is in the flash entry, not in RAM.
template<class C, typename... Ts>
class ApplyScriptWaitAction final
    : public ApplyQueuedAsyncAction<ScriptWaitActionBase<C, Ts...>, ApplyScriptWaitEntry<C, Ts...>, Ts...> {
 public:
  using ApplyQueuedAsyncAction<ScriptWaitActionBase<C, Ts...>, ApplyScriptWaitEntry<C, Ts...>,
                               Ts...>::ApplyQueuedAsyncAction;

  void loop() override { this->loop_for_(this->entry_->script); }
};

}  // namespace esphome::script
