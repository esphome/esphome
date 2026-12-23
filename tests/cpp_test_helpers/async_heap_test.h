#pragma once

// Checks that a fold allocates no more per run than its plain action. A test file instantiates the suite with its
// kinds of wait: SCALAR_ALLOCATIONS, and Waits<Ts...> with a plain and a merged action, start_wait() and end_wait().

#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <type_traits>

#include "esphome/core/automation.h"

#include "heap_probe.h"

namespace esphome::testing {

template<typename... Ts> void count_run(const uint8_t &running, const Ts &...x) {}

template<typename... Ts> class CountAction : public Action<Ts...> {
 public:
  void play(const Ts &...x) override { this->count++; }
  int count{0};
};

/// Allocations of one run, from play_complex() until the rest of the list has run. A first run fills anything
/// allocated once (the scheduler's item pool), so the count is of the steady state.
template<class W, typename A, typename... Ts>
size_t allocations_of_one_run(W &waits, A &action, CountAction<Ts...> &next, std::type_identity_t<const Ts &>... x) {
  ActionList<Ts...> list;
  list.add_action(&action);
  list.add_action(&next);
  auto run_once = [&]() {
    const int before = next.count;
    waits.start_wait(action);
    list.play(x...);
    for (int i = 0; i < 500 && next.count == before; i++)
      waits.end_wait(action);
    EXPECT_EQ(next.count, before + 1);
  };
  run_once();
  const size_t start = heap_probe::allocations();
  run_once();
  return heap_probe::allocations() - start;
}

struct RunAllocations {
  size_t plain;
  size_t merged;
};

/// Allocations of one run of the plain and of the folded action, with the same arguments.
template<class Kind, typename... Ts> RunAllocations allocations_of(std::type_identity_t<const Ts &>... x) {
  // Declared before the actions that link to it, so it outlives them
  CountAction<Ts...> next;
  typename Kind::template Waits<Ts...> waits;
  const size_t plain = allocations_of_one_run(waits, waits.plain, next, x...);
  return {plain, allocations_of_one_run(waits, waits.merged, next, x...)};
}

template<class Kind> class ApplyAsyncHeapTest : public ::testing::Test {
 protected:
  void SetUp() override {
    // Skipped without AddressSanitizer, so the suite's test list is the same in every build
    if (!heap_probe::AVAILABLE)
      GTEST_SKIP() << "allocation counting requires an AddressSanitizer build";
    ASSERT_TRUE(heap_probe::install()) << "AddressSanitizer refused another malloc hook pair";
  }
};
TYPED_TEST_SUITE_P(ApplyAsyncHeapTest);

TYPED_TEST_P(ApplyAsyncHeapTest, NoArgsSameAsPlain) {
  const RunAllocations runs = allocations_of<TypeParam>();
  EXPECT_EQ(runs.plain, TypeParam::SCALAR_ALLOCATIONS);
  EXPECT_EQ(runs.merged, runs.plain);
}

TYPED_TEST_P(ApplyAsyncHeapTest, Uint32ArgSameAsPlain) {
  const RunAllocations runs = allocations_of<TypeParam, uint32_t>(7);
  EXPECT_EQ(runs.plain, TypeParam::SCALAR_ALLOCATIONS);
  EXPECT_EQ(runs.merged, runs.plain);
}

TYPED_TEST_P(ApplyAsyncHeapTest, StringArgSameAsPlain) {
  // Longer than the small string buffer, so the copy the wait keeps allocates in both
  const std::string text(40, 'x');
  const RunAllocations runs = allocations_of<TypeParam, const std::string &>(text);
  EXPECT_GT(runs.plain, 0u);
  EXPECT_EQ(runs.merged, runs.plain);
}

REGISTER_TYPED_TEST_SUITE_P(ApplyAsyncHeapTest, NoArgsSameAsPlain, Uint32ArgSameAsPlain, StringArgSameAsPlain);

}  // namespace esphome::testing
