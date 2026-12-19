#include <gtest/gtest.h>
#include <utility>

#include "esphome/core/automation.h"

namespace esphome::core::testing {

namespace {

/// Counts how often it is copied; a move is free.
struct CopyCounter {
  explicit CopyCounter(int *copies) : copies(copies) {}
  CopyCounter(const CopyCounter &other) : copies(other.copies) { (*this->copies)++; }
  CopyCounter(CopyCounter &&other) noexcept = default;
  CopyCounter &operator=(const CopyCounter &other) = default;
  CopyCounter &operator=(CopyCounter &&other) noexcept = default;
  ~CopyCounter() = default;
  int *copies;
};

// By value, like a codegen lambda for a trigger argument; moving it on costs no copy
int take(CopyCounter counter) {
  const CopyCounter kept = std::move(counter);
  return *kept.copies;
}

}  // namespace

// The argument is copied once into value(), then moved on to the function, not copied a second time
TEST(TemplatableFn, ValueCopiesTheArgumentOnce) {
  TemplatableFn<int, CopyCounter> fn(take);
  int copies = 0;
  const CopyCounter counter(&copies);
  EXPECT_EQ(fn.value(counter), 1);
}

TEST(TemplatableFn, ValueOrCopiesTheArgumentOnce) {
  TemplatableFn<int, CopyCounter> fn(take);
  int copies = 0;
  const CopyCounter counter(&copies);
  EXPECT_EQ(fn.value_or(counter, -1), 1);
}

TEST(TemplatableFn, OptionalValueCopiesTheArgumentOnce) {
  TemplatableFn<int, CopyCounter> fn(take);
  int copies = 0;
  const CopyCounter counter(&copies);
  EXPECT_EQ(fn.optional_value(counter).value_or(-1), 1);
}

}  // namespace esphome::core::testing
