#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <type_traits>

#include "esphome/components/script/script.h"

#include "async_heap_probe.h"

namespace esphome::script::testing {

namespace {

class FakeScript {
 public:
  bool is_running() const { return this->running; }
  bool running{true};
};

template<typename... Ts> void count_run(const uint8_t &running, const Ts &...x) {}

template<typename... Ts> class CountAction : public Action<Ts...> {
 public:
  void play(const Ts &...x) override { this->count++; }
  int count{0};
};

/// Allocations of one queued wait, from play_complex() until loop() has run what follows it. A first run warms up
/// anything allocated once, so the count is of the steady state.
template<typename A, typename... Ts>
size_t allocations_of_one_run(A &action, FakeScript &script, CountAction<Ts...> &next,
                              std::type_identity_t<const Ts &>... x) {
  ActionList<Ts...> list;
  list.add_action(&action);
  list.add_action(&next);
  auto run_once = [&]() {
    const int before = next.count;
    script.running = true;
    list.play(x...);
    script.running = false;
    action.loop();
    EXPECT_EQ(next.count, before + 1);
  };
  run_once();
  const size_t start = esphome::testing::async_heap::allocations();
  run_once();
  return esphome::testing::async_heap::allocations() - start;
}

/// The fold allocates what the plain action does with the same arguments; the queued wait is one list node.
template<typename... Ts> void expect_same_as_plain(std::type_identity_t<const Ts &>... x) {
  // Declared before the actions that link to it, so it outlives them
  CountAction<Ts...> next;
  FakeScript script;
  ScriptWaitAction<FakeScript, Ts...> plain(&script);
  const ApplyScriptWaitEntry<FakeScript, Ts...> entry{{count_run<Ts...>, count_run<Ts...>}, &script};
  ApplyScriptWaitAction<FakeScript, Ts...> merged(&entry);
  const size_t plain_count = allocations_of_one_run<decltype(plain), Ts...>(plain, script, next, x...);
  const size_t merged_count = allocations_of_one_run<decltype(merged), Ts...>(merged, script, next, x...);
  EXPECT_EQ(merged_count, plain_count);
  EXPECT_GT(plain_count, 0u);
}

}  // namespace

class ApplyScriptWaitHeap : public ::testing::Test {
 protected:
  void SetUp() override {
    // Skipped without AddressSanitizer, so the suite's test list is the same in every build
    if (!esphome::testing::async_heap::AVAILABLE)
      GTEST_SKIP() << "allocation counting requires an AddressSanitizer build";
    ASSERT_TRUE(esphome::testing::async_heap::install()) << "AddressSanitizer refused another malloc hook pair";
  }
};

TEST_F(ApplyScriptWaitHeap, NoArgsSameAsPlainScriptWait) { expect_same_as_plain<>(); }

TEST_F(ApplyScriptWaitHeap, Uint32ArgSameAsPlainScriptWait) { expect_same_as_plain<uint32_t>(7); }

TEST_F(ApplyScriptWaitHeap, StringArgSameAsPlainScriptWait) {
  // Longer than the small string buffer, so the copy the wait keeps allocates in both
  const std::string text(40, 'x');
  expect_same_as_plain<const std::string &>(text);
}

}  // namespace esphome::script::testing
