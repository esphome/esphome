#include <gtest/gtest.h>

#include <atomic>
#include <cstdint>
#include <string>

#include "esphome/components/script/script.h"

// The allocation counters rely on AddressSanitizer's malloc hooks, as in modbus/heap_probe_test.cpp.
#ifndef __has_feature
#define __has_feature(x) 0
#endif
#if defined(__SANITIZE_ADDRESS__) || __has_feature(address_sanitizer)
#define HEAP_PROBE_HAS_ASAN
#endif

#ifdef HEAP_PROBE_HAS_ASAN

static std::atomic<size_t> g_script_wait_alloc_count{0};

static void script_wait_malloc_hook(const volatile void *, size_t) { g_script_wait_alloc_count++; }
static void script_wait_free_hook(const volatile void *) {}

extern "C" int __sanitizer_install_malloc_and_free_hooks(void (*malloc_hook)(const volatile void *, size_t),
                                                         void (*free_hook)(const volatile void *));

[[maybe_unused]] static const int g_script_wait_hooks_installed =
    __sanitizer_install_malloc_and_free_hooks(script_wait_malloc_hook, script_wait_free_hook);

namespace esphome::script::testing {

namespace {

int g_next = 0;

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
  const size_t start = g_script_wait_alloc_count;
  run_once();
  return g_script_wait_alloc_count - start;
}

template<typename... Ts> void expect_same_as_plain(const Ts &...x) {
  FakeScript script;
  ScriptWaitAction<FakeScript, Ts...> plain(&script);
  ApplyAsyncAction<ScriptWaitAction<FakeScript, Ts...>, count_run<Ts...>, count_run<Ts...>, Ts...> merged(&script);
  const size_t plain_count = allocations_of_one_run(plain, script, x...);
  const size_t merged_count = allocations_of_one_run(merged, script, x...);
  EXPECT_EQ(merged_count, plain_count);
  // The queued wait itself is one list node
  EXPECT_GT(plain_count, 0u);
}

}  // namespace

TEST(ApplyScriptWaitHeap, ScalarArgsSameAsPlainScriptWait) {
  expect_same_as_plain<>();
  expect_same_as_plain<uint32_t>(7);
}

TEST(ApplyScriptWaitHeap, StringArgSameAsPlainScriptWait) {
  // Longer than the small string buffer, so the copy the wait keeps allocates in both
  expect_same_as_plain<std::string>(std::string(40, 'x'));
}

}  // namespace esphome::script::testing

#else  // !HEAP_PROBE_HAS_ASAN

// Stub every ASan-gated test name, so the suite's test list is identical in every build configuration.
namespace esphome::script::testing {
TEST(ApplyScriptWaitHeap, ScalarArgsSameAsPlainScriptWait) {
  GTEST_SKIP() << "allocation counting requires an AddressSanitizer build";
}
TEST(ApplyScriptWaitHeap, StringArgSameAsPlainScriptWait) {
  GTEST_SKIP() << "allocation counting requires an AddressSanitizer build";
}
}  // namespace esphome::script::testing

#endif  // HEAP_PROBE_HAS_ASAN
