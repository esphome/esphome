#include <gtest/gtest.h>

#include <atomic>
#include <cstdint>
#include <string>

#include "esphome/components/script/script.h"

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

namespace esphome::script::testing {

namespace {

int g_next = 0;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

class FakeScript {
 public:
  bool is_running() const { return this->running; }
  bool running{true};
};

template<typename... Ts> void count_run(const uint8_t &running, const Ts &...x) {}

template<typename... Ts> class CountAction : public Action<Ts...> {
 public:
  void play(const Ts &...x) override { g_next++; }
};

/// Allocations of one queued wait, from play_complex() until loop() has run what follows it. A first run warms up
/// anything allocated once, so the count is of the steady state.
template<typename A, typename... Ts> size_t allocations_of_one_run(A &action, FakeScript &script, const Ts &...x) {
  CountAction<Ts...> next;
  ActionList<Ts...> list;
  list.add_action(&action);
  list.add_action(&next);
  auto run_once = [&]() {
    const int before = g_next;
    script.running = true;
    list.play(x...);
    script.running = false;
    action.loop();
    EXPECT_EQ(g_next, before + 1);
  };
  run_once();
  const size_t start = esphome::testing::async_heap::allocations();
  run_once();
  return esphome::testing::async_heap::allocations() - start;
}

template<typename... Ts> void expect_same_as_plain(const Ts &...x) {
  FakeScript script;
  ScriptWaitAction<FakeScript, Ts...> plain(&script);
  static constexpr ApplyAsyncFns<Ts...> ENTRY{count_run<Ts...>, count_run<Ts...>};
  ApplyAsyncAction<ScriptWaitAction<FakeScript, Ts...>, ApplyAsyncFns<Ts...>, Ts...> merged(&ENTRY, &script);
  const size_t plain_count = allocations_of_one_run(plain, script, x...);
  const size_t merged_count = allocations_of_one_run(merged, script, x...);
  EXPECT_EQ(merged_count, plain_count);
  // The queued wait itself is one list node
  EXPECT_GT(plain_count, 0u);
}

}  // namespace

TEST(ApplyScriptWaitHeap, ScalarArgsSameAsPlainScriptWait) {
  // Skipped without AddressSanitizer, so the suite's test list is the same in every build
  if (!esphome::testing::async_heap::AVAILABLE)
    GTEST_SKIP() << "allocation counting requires an AddressSanitizer build";
  ASSERT_TRUE(esphome::testing::async_heap::install()) << "AddressSanitizer refused another malloc hook pair";
  expect_same_as_plain<>();
  expect_same_as_plain<uint32_t>(7);
}

TEST(ApplyScriptWaitHeap, StringArgSameAsPlainScriptWait) {
  if (!esphome::testing::async_heap::AVAILABLE)
    GTEST_SKIP() << "allocation counting requires an AddressSanitizer build";
  ASSERT_TRUE(esphome::testing::async_heap::install()) << "AddressSanitizer refused another malloc hook pair";
  // Longer than the small string buffer, so the copy the wait keeps allocates in both
  expect_same_as_plain<std::string>(std::string(40, 'x'));
}

}  // namespace esphome::script::testing
