#include <gtest/gtest.h>
#include <cstdint>
#include <string>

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
  /// The copies made to get here; non-const, as a by-value parameter the callee owns
  int copies_so_far() { return *this->copies; }
  int *copies;
};

// By value, like a codegen lambda for a trigger argument; returns the copies made to get here
int take(CopyCounter counter) { return counter.copies_so_far(); }
// As a string of that many 'x's
std::string take_text(CopyCounter counter) { return std::string(counter.copies_so_far(), 'x'); }

// By reference, as for a trigger that passes its data by (mutable) reference
int take_const_ref(const CopyCounter &counter) { return *counter.copies; }
int take_ref(CopyCounter &counter) { return counter.copies_so_far(); }

}  // namespace

// The argument is copied once into the call, then moved on to the function, not copied again
TEST(TemplatableFn, CopiesTheArgumentOnce) {
  const TemplatableFn<int, CopyCounter> fn(take);
  int value_copies = 0;
  int value_or_copies = 0;
  int optional_copies = 0;
  const CopyCounter value_arg(&value_copies);
  const CopyCounter value_or_arg(&value_or_copies);
  const CopyCounter optional_arg(&optional_copies);
  EXPECT_EQ(fn.value(value_arg), 1);
  EXPECT_EQ(fn.value_or(value_or_arg, -1), 1);
  EXPECT_EQ(fn.optional_value(optional_arg).value_or(-1), 1);
}

TEST(TemplatableValue, CopiesTheArgumentOnce) {
  const TemplatableValue<int, CopyCounter> fn(take);
  int value_copies = 0;
  int value_or_copies = 0;
  int optional_copies = 0;
  const CopyCounter value_arg(&value_copies);
  const CopyCounter value_or_arg(&value_or_copies);
  const CopyCounter optional_arg(&optional_copies);
  EXPECT_EQ(fn.value(value_arg), 1);
  EXPECT_EQ(fn.value_or(value_or_arg, -1), 1);
  EXPECT_EQ(fn.optional_value(optional_arg).value_or(-1), 1);
}

TEST(TemplatableValue, StringCopiesTheArgumentOnce) {
  const TemplatableValue<std::string, CopyCounter> stateless(take_text);
  const std::string suffix = "!";
  // A captured value keeps it from converting to a function pointer, so it is held in a std::function
  const TemplatableValue<std::string, CopyCounter> stateful(
      [suffix](CopyCounter counter) { return std::string(counter.copies_so_far(), 'x') + suffix; });
  int stateless_copies = 0;
  int stateful_copies = 0;
  int value_or_copies = 0;
  int optional_copies = 0;
  const CopyCounter stateless_arg(&stateless_copies);
  const CopyCounter stateful_arg(&stateful_copies);
  const CopyCounter value_or_arg(&value_or_copies);
  const CopyCounter optional_arg(&optional_copies);
  EXPECT_EQ(stateless.value(stateless_arg), "x");
  EXPECT_EQ(stateful.value(stateful_arg), "x!");
  EXPECT_EQ(stateless.value_or(value_or_arg, "none"), "x");
  EXPECT_EQ(stateless.optional_value(optional_arg).value_or("none"), "x");
}

// Reference argument types pass through as references, with no copy; std::move would not compile for `CopyCounter &`
TEST(TemplatableFn, ReferenceArgumentsAreNotCopied) {
  const TemplatableFn<int, const CopyCounter &> by_const_ref(take_const_ref);
  const TemplatableFn<int, CopyCounter &> by_ref(take_ref);
  int copies = 0;
  CopyCounter counter(&copies);
  EXPECT_EQ(by_const_ref.value(counter), 0);
  EXPECT_EQ(by_const_ref.value_or(counter, -1), 0);
  EXPECT_EQ(by_const_ref.optional_value(counter).value_or(-1), 0);
  EXPECT_EQ(by_ref.value(counter), 0);
  EXPECT_EQ(by_ref.value_or(counter, -1), 0);
  EXPECT_EQ(by_ref.optional_value(counter).value_or(-1), 0);
}

TEST(TemplatableValue, ReferenceArgumentsAreNotCopied) {
  const TemplatableValue<int, const CopyCounter &> by_const_ref(take_const_ref);
  const TemplatableValue<int, CopyCounter &> by_ref(take_ref);
  int copies = 0;
  CopyCounter counter(&copies);
  EXPECT_EQ(by_const_ref.value(counter), 0);
  EXPECT_EQ(by_const_ref.value_or(counter, -1), 0);
  EXPECT_EQ(by_const_ref.optional_value(counter).value_or(-1), 0);
  EXPECT_EQ(by_ref.value(counter), 0);
  EXPECT_EQ(by_ref.value_or(counter, -1), 0);
  EXPECT_EQ(by_ref.optional_value(counter).value_or(-1), 0);
}

// A stateless lambda whose return type only converts to T goes through the deprecated casting trampoline, which
// forwards the argument too
TEST(TemplatableFn, CastingTrampolineCopiesTheArgumentOnce) {
  const TemplatableFn<int, CopyCounter> fn([](CopyCounter counter) -> int16_t { return counter.copies_so_far(); });
  int copies = 0;
  const CopyCounter counter(&copies);
  EXPECT_EQ(fn.value(counter), 1);
}

TEST(TemplatableValue, CastingTrampolineCopiesTheArgumentOnce) {
  const TemplatableValue<int, CopyCounter> fn([](CopyCounter counter) -> int16_t { return counter.copies_so_far(); });
  int copies = 0;
  const CopyCounter counter(&copies);
  EXPECT_EQ(fn.value(counter), 1);
}

}  // namespace esphome::core::testing
