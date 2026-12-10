#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/core/scheduler.h"

#include <gtest/gtest.h>

#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <thread>

namespace esphome::core::testing {

class CallbackStorageComponent : public Component {};

// N words of captures: INLINE_WORDS fit (12 bytes on the chips, 24 on this host), one more does not
template<size_t N> struct Words {
  uintptr_t w[N];
  void operator()() const {}
};

static_assert(SchedulerCallback::FITS_INLINE<Words<SchedulerCallback::INLINE_WORDS>>);
static_assert(!SchedulerCallback::FITS_INLINE<Words<SchedulerCallback::INLINE_WORDS + 1>>);
static_assert(!SchedulerCallback::FITS_INLINE<decltype([s = std::string()]() { (void) s; })>);

static void run_due(Scheduler &scheduler) {
  std::this_thread::sleep_for(std::chrono::milliseconds(5));
  scheduler.call(millis());
}

// Runs a callable capturing N words plus a pointer and returns what it saw
template<size_t N> static uintptr_t run_words() {
  Scheduler scheduler;
  CallbackStorageComponent component;
  uintptr_t seen = 0;
  Words<N> words{};
  words.w[0] = 1;
  words.w[N - 1] += 320;
  auto f = [words, out = &seen]() { *out = words.w[0] + words.w[N - 1]; };
  static_assert(SchedulerCallback::FITS_INLINE<decltype(f)> == (N < SchedulerCallback::INLINE_WORDS));
  scheduler.set_timeout(&component, "words", 1, std::move(f));
  run_due(scheduler);
  scheduler.trim_freelist();
  return seen;
}

// One word short of INLINE_WORDS plus the pointer fills the inline slot exactly; INLINE_WORDS plus it is boxed
TEST(SchedulerCallbackStorage, InlineAndBoxedCallbacksSeeTheirCaptures) {
  EXPECT_EQ(run_words<SchedulerCallback::INLINE_WORDS - 1>(), 321u);
  EXPECT_EQ(run_words<SchedulerCallback::INLINE_WORDS>(), 321u);
}

// A callable taking a Key gets its timer's key, inline or boxed; a self-keyed timer's key is the pointer. A callable
// taking an integer is not handed the key, as nothing converts to Key.
TEST(SchedulerCallbackStorage, KeyedCallbackReceivesItsKey) {
  Scheduler scheduler;
  int inline_self = 0;
  int boxed_self = 0;
  uintptr_t inline_key = 0;
  uintptr_t boxed_key = 0;
  auto inline_f = [out = &inline_key](SchedulerCallback::Key key) { *out = key.value; };
  auto boxed_f = [s = std::string(), out = &boxed_key](SchedulerCallback::Key key) {
    (void) s;
    *out = key.value;
  };
  static_assert(!std::is_constructible_v<SchedulerCallback, decltype([](uint32_t) {})>);
  static_assert(SchedulerCallback::FITS_INLINE<decltype(inline_f)>);
  static_assert(!SchedulerCallback::FITS_INLINE<decltype(boxed_f)>);
  scheduler.set_timeout(&inline_self, 1, std::move(inline_f));
  scheduler.set_timeout(&boxed_self, 1, std::move(boxed_f));
  run_due(scheduler);
  EXPECT_EQ(inline_key, reinterpret_cast<uintptr_t>(&inline_self));
  EXPECT_EQ(boxed_key, reinterpret_cast<uintptr_t>(&boxed_self));
  scheduler.trim_freelist();
}

// A callable that can be called with no arguments is, even if it could also take the key
TEST(SchedulerCallbackStorage, NullaryCallIsPreferred) {
  Scheduler scheduler;
  int defaulted_self = 0;
  int variadic_self = 0;
  uintptr_t defaulted_value = 1;
  size_t variadic_args = 1;
  scheduler.set_timeout(&defaulted_self, 1, [out = &defaulted_value](uintptr_t value = 0) { *out = value; });
  scheduler.set_timeout(&variadic_self, 1, [out = &variadic_args](auto... key) { *out = sizeof...(key); });
  run_due(scheduler);
  EXPECT_EQ(defaulted_value, 0u);
  EXPECT_EQ(variadic_args, 0u);
  scheduler.trim_freelist();
}

// An inline interval keeps its own copy of the captures, so a mutable lambda's state carries over between runs
TEST(SchedulerCallbackStorage, InlineIntervalKeepsMutableState) {
  Scheduler scheduler;
  CallbackStorageComponent component;
  uint32_t last = 0;
  scheduler.set_interval(&component, "count", 1, [count = uint32_t{0}, out = &last]() mutable { *out = ++count; });
  for (int i = 0; i < 3; i++)
    run_due(scheduler);
  EXPECT_GE(last, 3u);
  scheduler.cancel_interval(&component, "count");
  scheduler.call(millis());
  scheduler.trim_freelist();
}

// A pooled item is reused for either storage, in either order; a box is freed once its timeout has run or been
// cancelled
TEST(SchedulerCallbackStorage, PooledItemsSwitchStorage) {
  Scheduler scheduler;
  CallbackStorageComponent component;
  auto token = std::make_shared<int>(0);
  int runs = 0;
  int *counter = &runs;

  scheduler.set_timeout(&component, "a", 1, [counter]() { ++*counter; });
  run_due(scheduler);
  scheduler.set_timeout(&component, "b", 1, [token, counter]() { ++*counter; });
  EXPECT_EQ(token.use_count(), 2);
  run_due(scheduler);
  EXPECT_EQ(token.use_count(), 1);
  scheduler.set_timeout(&component, "c", 1, [counter]() { ++*counter; });
  run_due(scheduler);
  EXPECT_EQ(runs, 3);

  scheduler.set_timeout(&component, "cancelled", 10000, [token]() {});
  scheduler.process_to_add();
  EXPECT_EQ(token.use_count(), 2);
  scheduler.cancel_timeout(&component, "cancelled");
  scheduler.call(millis());
  EXPECT_EQ(token.use_count(), 1);
  scheduler.trim_freelist();
}

// SCHEDULER_DONT_RUN makes no item, so the box must be freed right away
TEST(SchedulerCallbackStorage, DontRunFreesTheBox) {
  Scheduler scheduler;
  CallbackStorageComponent component;
  auto token = std::make_shared<int>(0);
  scheduler.set_timeout(&component, "never", SCHEDULER_DONT_RUN, [token]() {});
  EXPECT_EQ(token.use_count(), 1);
}

// A capture whose destructor reschedules the same key: SCHEDULER_DONT_RUN must cancel the old timer before freeing
// the box, or the cancel would remove the replacement
TEST(SchedulerCallbackStorage, DontRunCancelsBeforeFreeing) {
  struct Rearm {
    Scheduler *scheduler;
    CallbackStorageComponent *component;
    bool *ran;
    bool armed{true};
    Rearm(Scheduler *s, CallbackStorageComponent *c, bool *r) : scheduler(s), component(c), ran(r) {}
    Rearm(Rearm &&other) noexcept : scheduler(other.scheduler), component(other.component), ran(other.ran) {
      other.armed = false;  // only the last owner, the boxed copy, reschedules
    }
    ~Rearm() {
      if (this->armed)
        this->scheduler->set_timeout(this->component, "key", 1, [r = this->ran]() { *r = true; });
    }
  };
  Scheduler scheduler;
  CallbackStorageComponent component;
  bool old_ran = false;
  bool new_ran = false;
  scheduler.set_timeout(&component, "key", 1, [&old_ran]() { old_ran = true; });
  scheduler.set_timeout(&component, "key", SCHEDULER_DONT_RUN,
                        [rearm = Rearm(&scheduler, &component, &new_ran)]() { (void) rearm; });
  run_due(scheduler);
  EXPECT_FALSE(old_ran);
  EXPECT_TRUE(new_ran);
  scheduler.trim_freelist();
}

// A std::function handed in as an lvalue is copied into a box, as an rvalue moved; both run
TEST(SchedulerCallbackStorage, StdFunctionArgumentsStillWork) {
  Scheduler scheduler;
  CallbackStorageComponent component;
  int runs = 0;
  std::function<void()> f = [&runs]() { runs++; };
  scheduler.set_timeout(&component, "copy", 1, f);
  scheduler.set_timeout(&component, "move", 1, std::move(f));
  run_due(scheduler);
  EXPECT_EQ(runs, 2);
  scheduler.trim_freelist();
}

}  // namespace esphome::core::testing
