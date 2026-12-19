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

// The allocation counter relies on AddressSanitizer's malloc hooks, as in modbus/heap_probe_test.cpp.
#ifndef __has_feature
#define __has_feature(x) 0
#endif
#if defined(__SANITIZE_ADDRESS__) || __has_feature(address_sanitizer)
#define HEAP_PROBE_HAS_ASAN
extern "C" int __sanitizer_install_malloc_and_free_hooks(void (*malloc_hook)(const volatile void *, size_t),
                                                         void (*free_hook)(const volatile void *));
#endif

// AddressSanitizer takes only five hook pairs per binary, and every test links into one, so each async fold heap
// test defines this namespace word for word: the inline functions merge and install one shared pair.
namespace esphome::testing::async_heap {
inline std::atomic<size_t> &allocations() {
  static std::atomic<size_t> count{0};
  return count;
}
inline void malloc_hook(const volatile void * /*ptr*/, size_t /*size*/) { allocations()++; }
inline void free_hook(const volatile void * /*ptr*/) {}
#ifdef HEAP_PROBE_HAS_ASAN
inline constexpr bool AVAILABLE = true;
/// Installs the shared hooks once; false if AddressSanitizer refused them (more than five pairs in the binary).
inline bool install() {
  static const bool installed = __sanitizer_install_malloc_and_free_hooks(malloc_hook, free_hook) != 0;
  return installed;
}
#else
inline constexpr bool AVAILABLE = false;
inline bool install() { return false; }
#endif
}  // namespace esphome::testing::async_heap

namespace esphome::core::testing {

namespace {

int g_next = 0;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

template<typename... Ts> void count_run(const uint8_t &running, const Ts &...x) {}

template<typename... Ts> class CountAction : public Action<Ts...> {
 public:
  void play(const Ts &...x) override { g_next++; }
};

/// Each kind of wait: a plain and a folded action for an argument list, and end_wait(), which ends the wait.
struct DelayKind {
  // A delay keeps scalar arguments in the scheduler item, so a run allocates nothing
  static constexpr size_t SCALAR_ALLOCATIONS = 0;
  // How many fewer allocations a fold makes than the plain action with a string argument
  static constexpr size_t STRING_FOLD_SAVES = 0;
  // By value: a delay's duration is a plain function of the trigger arguments
  // NOLINTBEGIN(performance-unnecessary-value-param)
  template<typename... Ts> static uint32_t one_ms(Ts... /*x*/) { return 1; }
  // NOLINTEND(performance-unnecessary-value-param)
  template<typename... Ts> struct Waits {
    Waits() { this->plain.set_delay(one_ms<Ts...>); }
    template<class A> void start_wait(A & /*action*/) {}
    template<class A> void end_wait(A & /*action*/) {
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
      App.scheduler.call(millis());
    }
    static constexpr ApplyDelayEntry<Ts...> ENTRY{{count_run<Ts...>, count_run<Ts...>}, one_ms<Ts...>};
    DelayAction<Ts...> plain;
    ApplyDelayAction<Ts...> merged{&ENTRY};
  };
};

bool g_ready = false;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

template<typename... Ts> class ReadyCondition : public Condition<Ts...> {
 public:
  bool check(const Ts &...x) override { return g_ready; }
};

struct WaitUntilKind {
  // Each queued wait is a list node
  static constexpr size_t SCALAR_ALLOCATIONS = 1;
  // A plain wait_until copies a string argument to ask its unset timeout; the fold reads the timeout from flash
  static constexpr size_t STRING_FOLD_SAVES = 1;
  template<typename... Ts> struct Waits {
    template<class A> void start_wait(A & /*action*/) { g_ready = false; }
    template<class A> void end_wait(A &action) {
      g_ready = true;
      action.loop();
    }
    static constexpr ApplyWaitUntilEntry<Ts...> ENTRY{{count_run<Ts...>, count_run<Ts...>}, nullptr};
    ReadyCondition<Ts...> condition;
    WaitUntilAction<Ts...> plain{&this->condition};
    ApplyWaitUntilAction<Ts...> merged{&ENTRY, &this->condition};
  };
};

/// Allocations of one run, from play_complex() until the rest of the list has run. A first run fills anything
/// allocated once (the scheduler's item pool), so the count is of the steady state.
template<class W, typename A, typename... Ts>
size_t allocations_of_one_run(W &waits, A &action, CountAction<Ts...> &next, const Ts &...x) {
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
  const size_t start = esphome::testing::async_heap::allocations();
  run_once();
  return esphome::testing::async_heap::allocations() - start;
}

struct RunAllocations {
  size_t plain;
  size_t merged;
};

/// Allocations of one run of the plain and of the folded action, with the same arguments.
template<class Kind, typename... Ts> RunAllocations allocations_of(const Ts &...x) {
  // Declared before the actions that link to it, so it outlives them
  CountAction<Ts...> next;
  typename Kind::template Waits<Ts...> waits;
  const size_t plain = allocations_of_one_run(waits, waits.plain, next, x...);
  return {plain, allocations_of_one_run(waits, waits.merged, next, x...)};
}

}  // namespace

template<class Kind> class ApplyAsyncHeapTest : public ::testing::Test {
 protected:
  void SetUp() override {
    // Skipped without AddressSanitizer, so the suite's test list is the same in every build
    if (!esphome::testing::async_heap::AVAILABLE)
      GTEST_SKIP() << "allocation counting requires an AddressSanitizer build";
    ASSERT_TRUE(esphome::testing::async_heap::install()) << "AddressSanitizer refused another malloc hook pair";
  }
};
using AsyncHeapKinds = ::testing::Types<DelayKind, WaitUntilKind>;
TYPED_TEST_SUITE(ApplyAsyncHeapTest, AsyncHeapKinds);

TYPED_TEST(ApplyAsyncHeapTest, NoArgsSameAsPlain) {
  const RunAllocations runs = allocations_of<TypeParam>();
  EXPECT_EQ(runs.plain, TypeParam::SCALAR_ALLOCATIONS);
  EXPECT_EQ(runs.merged, runs.plain);
}

TYPED_TEST(ApplyAsyncHeapTest, Uint32ArgSameAsPlain) {
  const RunAllocations runs = allocations_of<TypeParam, uint32_t>(7);
  EXPECT_EQ(runs.plain, TypeParam::SCALAR_ALLOCATIONS);
  EXPECT_EQ(runs.merged, runs.plain);
}

TYPED_TEST(ApplyAsyncHeapTest, StringArgNoMoreThanPlain) {
  // Longer than the small string buffer, so the copy the wait keeps allocates in both
  const RunAllocations runs = allocations_of<TypeParam>(std::string(40, 'x'));
  EXPECT_GT(runs.merged, 0u);
  EXPECT_EQ(runs.plain - runs.merged, TypeParam::STRING_FOLD_SAVES);
}

}  // namespace esphome::core::testing
