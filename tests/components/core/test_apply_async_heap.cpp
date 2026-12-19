#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <string>
#include <thread>

#include "esphome/core/application.h"
#include "esphome/core/automation.h"
#include "esphome/core/base_automation.h"
#include "esphome/core/hal.h"

// The allocation counters rely on AddressSanitizer's malloc hooks, as in modbus/heap_probe_test.cpp.
#ifndef __has_feature
#define __has_feature(x) 0
#endif
#if defined(__SANITIZE_ADDRESS__) || __has_feature(address_sanitizer)
#define HEAP_PROBE_HAS_ASAN
#endif

#ifdef HEAP_PROBE_HAS_ASAN

static std::atomic<size_t> g_async_alloc_count{0};

static void async_malloc_hook(const volatile void *, size_t) { g_async_alloc_count++; }
static void async_free_hook(const volatile void *) {}

extern "C" int __sanitizer_install_malloc_and_free_hooks(void (*malloc_hook)(const volatile void *, size_t),
                                                         void (*free_hook)(const volatile void *));

[[maybe_unused]] static const int g_async_hooks_installed =
    __sanitizer_install_malloc_and_free_hooks(async_malloc_hook, async_free_hook);

namespace esphome::core::testing {

namespace {

int g_next = 0;

template<typename... Ts> void count_run(const uint8_t &running, const Ts &...x) {}

template<typename... Ts> class CountAction : public Action<Ts...> {
 public:
  void play(const Ts &...x) override { g_next++; }
};

/// Each kind of wait: a plain and a folded action for an argument list, and end_wait(), which ends the wait.
struct DelayKind {
  // A delay keeps scalar arguments in the scheduler item, so a run allocates nothing
  static constexpr bool SCALAR_RUN_ALLOCATES = false;
  template<typename... Ts> struct Waits {
    Waits() {
      this->plain.set_delay([](Ts...) -> uint32_t { return 1; });
      this->merged.set_delay([](Ts...) -> uint32_t { return 1; });
    }
    template<class A> void start_wait(A & /*action*/) {}
    template<class A> void end_wait(A & /*action*/) {
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
      App.scheduler.call(millis());
    }
    DelayAction<Ts...> plain;
    ApplyAsyncAction<DelayAction<Ts...>, count_run<Ts...>, count_run<Ts...>, Ts...> merged;
  };
};

bool g_ready = false;

template<typename... Ts> class ReadyCondition : public Condition<Ts...> {
 public:
  bool check(const Ts &...x) override { return g_ready; }
};

struct WaitUntilKind {
  // Each queued wait is a list node
  static constexpr bool SCALAR_RUN_ALLOCATES = true;
  template<typename... Ts> struct Waits {
    template<class A> void start_wait(A & /*action*/) { g_ready = false; }
    template<class A> void end_wait(A &action) {
      g_ready = true;
      action.loop();
    }
    ReadyCondition<Ts...> condition;
    WaitUntilAction<Ts...> plain{&this->condition};
    ApplyAsyncAction<WaitUntilAction<Ts...>, count_run<Ts...>, count_run<Ts...>, Ts...> merged{&this->condition};
  };
};

/// Allocations of one run, from play_complex() until the rest of the list has run. A first run fills anything
/// allocated once (the scheduler's item pool), so the count is of the steady state.
template<class W, typename A, typename... Ts> size_t allocations_of_one_run(W &waits, A &action, const Ts &...x) {
  CountAction<Ts...> next;
  ActionList<Ts...> list;
  list.add_action(&action);
  list.add_action(&next);
  auto run_once = [&]() {
    const int before = g_next;
    waits.start_wait(action);
    list.play(x...);
    for (int i = 0; i < 500 && g_next == before; i++)
      waits.end_wait(action);
    EXPECT_EQ(g_next, before + 1);
  };
  run_once();
  const size_t start = g_async_alloc_count;
  run_once();
  return g_async_alloc_count - start;
}

/// The folded action allocates exactly what the plain one does with the same arguments.
template<class Kind, typename... Ts> size_t expect_same_as_plain(const Ts &...x) {
  typename Kind::template Waits<Ts...> waits;
  const size_t plain_count = allocations_of_one_run(waits, waits.plain, x...);
  const size_t merged_count = allocations_of_one_run(waits, waits.merged, x...);
  EXPECT_EQ(merged_count, plain_count);
  return merged_count;
}

}  // namespace

template<class Kind> class ApplyAsyncHeapTest : public ::testing::Test {};
using AsyncHeapKinds = ::testing::Types<DelayKind, WaitUntilKind>;
TYPED_TEST_SUITE(ApplyAsyncHeapTest, AsyncHeapKinds);

TYPED_TEST(ApplyAsyncHeapTest, ScalarArgsSameAsPlain) {
  for (size_t count : {expect_same_as_plain<TypeParam>(), expect_same_as_plain<TypeParam, uint32_t>(7)}) {
    if (TypeParam::SCALAR_RUN_ALLOCATES) {
      EXPECT_GT(count, 0u);
    } else {
      EXPECT_EQ(count, 0u);
    }
  }
}

TYPED_TEST(ApplyAsyncHeapTest, StringArgSameAsPlain) {
  // Longer than the small string buffer, so the copy the wait keeps allocates in both
  EXPECT_GT(expect_same_as_plain<TypeParam>(std::string(40, 'x')), 0u);
}

}  // namespace esphome::core::testing

#else  // !HEAP_PROBE_HAS_ASAN

// Stub every ASan-gated test name, so the suite's test list is identical in every build configuration.
namespace esphome::core::testing {
TEST(ApplyAsyncHeapTest, ScalarArgsSameAsPlain) {
  GTEST_SKIP() << "allocation counting requires an AddressSanitizer build";
}
TEST(ApplyAsyncHeapTest, StringArgSameAsPlain) {
  GTEST_SKIP() << "allocation counting requires an AddressSanitizer build";
}
}  // namespace esphome::core::testing

#endif  // HEAP_PROBE_HAS_ASAN
