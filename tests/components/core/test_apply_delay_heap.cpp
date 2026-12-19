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

static std::atomic<size_t> g_delay_alloc_count{0};

static void delay_malloc_hook(const volatile void *, size_t) { g_delay_alloc_count++; }
static void delay_free_hook(const volatile void *) {}

extern "C" int __sanitizer_install_malloc_and_free_hooks(void (*malloc_hook)(const volatile void *, size_t),
                                                         void (*free_hook)(const volatile void *));

[[maybe_unused]] static const int g_delay_hooks_installed =
    __sanitizer_install_malloc_and_free_hooks(delay_malloc_hook, delay_free_hook);

namespace esphome::core::testing {

namespace {

// A delay with merged runs, as the code generator declares it
template<auto Before, auto After, typename... Ts>
using ApplyDelayAction = ApplyAsyncAction<DelayAction<Ts...>, Before, After, Ts...>;

int g_runs = 0;
int g_next = 0;

template<typename... Ts> void count_run(const uint8_t &running, const Ts &...x) { g_runs++; }

template<typename... Ts> class CountAction : public Action<Ts...> {
 public:
  void play(const Ts &...x) override { g_next++; }
};

/// Allocations of one delay run, from play_complex() until the scheduler has run what follows it. A first run fills
/// the scheduler's item pool, so the count is of the steady state.
template<typename A, typename... Ts> size_t allocations_of_one_run(A &action, const Ts &...x) {
  CountAction<Ts...> next;
  ActionList<Ts...> list;
  list.add_action(&action);
  list.add_action(&next);
  action.set_delay([](Ts...) -> uint32_t { return 1; });
  auto run_once = [&]() {
    const int before = g_next;
    list.play(x...);
    for (int i = 0; i < 1000 && g_next == before; i++) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
      App.scheduler.call(millis());
    }
    EXPECT_EQ(g_next, before + 1);
  };
  run_once();
  const size_t start = g_delay_alloc_count;
  run_once();
  return g_delay_alloc_count - start;
}

}  // namespace

/// The merged action allocates exactly what a plain delay with the same arguments does.
template<auto Run, typename... Ts> void expect_same_as_plain(size_t expected, const Ts &...x) {
  DelayAction<Ts...> plain;
  ApplyDelayAction<Run, Run, Ts...> merged;
  const size_t plain_count = allocations_of_one_run(plain, x...);
  const size_t merged_count = allocations_of_one_run(merged, x...);
  EXPECT_EQ(merged_count, plain_count);
  EXPECT_EQ(merged_count, expected);
}

TEST(ApplyDelayHeap, ScalarArgsAllocateNothing) {
  expect_same_as_plain<count_run<>>(0);
  expect_same_as_plain<count_run<uint32_t>, uint32_t>(0, 7);
}

TEST(ApplyDelayHeap, StringArgSameAsPlainDelay) {
  DelayAction<std::string> plain;
  ApplyDelayAction<count_run<std::string>, count_run<std::string>, std::string> merged;
  // Longer than the small string buffer, so the copy the delay keeps allocates in both
  const std::string value(40, 'x');
  const size_t plain_count = allocations_of_one_run(plain, value);
  const size_t merged_count = allocations_of_one_run(merged, value);
  EXPECT_EQ(merged_count, plain_count);
  EXPECT_GT(plain_count, 0u);
}

}  // namespace esphome::core::testing

#else  // !HEAP_PROBE_HAS_ASAN

// Stub every ASan-gated test name, so the suite's test list is identical in every build configuration.
namespace esphome::core::testing {
TEST(ApplyDelayHeap, ScalarArgsAllocateNothing) {
  GTEST_SKIP() << "allocation counting requires an AddressSanitizer build";
}
TEST(ApplyDelayHeap, StringArgSameAsPlainDelay) {
  GTEST_SKIP() << "allocation counting requires an AddressSanitizer build";
}
}  // namespace esphome::core::testing

#endif  // HEAP_PROBE_HAS_ASAN
