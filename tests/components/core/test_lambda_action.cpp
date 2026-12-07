#include <gtest/gtest.h>

#include <array>
#include <functional>
#include <string>

#include "esphome/core/base_automation.h"

namespace esphome::testing {

TEST(LambdaActionTest, InlinePointerSizedCapture) {
  int total = 0;
  LambdaAction<int> action([&total](int value) { total += value; });
  action.play(3);
  action.play(4);
  EXPECT_EQ(total, 7);
}

// Heap-stored callables are never freed, so the tests below keep their objects static, as setup() does.
TEST(LambdaActionTest, LargeCapture) {
  int total = 0;
  std::array<int, 4> weights{1, 2, 3, 4};
  std::string label = "boxed";
  static LambdaAction<int> action(
      [&total, weights, label](int value) { total += value * weights[3] + static_cast<int>(label.size()); });
  action.play(2);
  EXPECT_EQ(total, 13);
}

TEST(LambdaActionTest, MutableLambdaKeepsState) {
  std::array<int, 3> seen{};
  static LambdaAction<int> action([&seen, calls = 0](int value) mutable { seen[calls++] = value; });
  action.play(5);
  action.play(6);
  action.play(7);
  EXPECT_EQ(seen, (std::array<int, 3>{5, 6, 7}));
}

TEST(LambdaActionTest, StdFunctionArgument) {
  int total = 0;
  std::function<void(int)> fn = [&total](int value) { total += value; };
  static LambdaAction<int> from_lvalue(fn);
  static LambdaAction<int> from_rvalue(std::move(fn));
  from_lvalue.play(1);
  from_rvalue.play(10);
  EXPECT_EQ(total, 11);
}

TEST(LambdaActionTest, ReferenceArgument) {
  std::string seen;
  LambdaAction<const std::string &> action([&seen](const std::string &value) { seen = value; });
  action.play(std::string("hello"));
  EXPECT_EQ(seen, "hello");
}

TEST(LambdaConditionTest, InlineCaptureReturnsResult) {
  int threshold = 5;
  LambdaCondition<int> condition([&threshold](int value) { return value > threshold; });
  EXPECT_TRUE(condition.check(6));
  EXPECT_FALSE(condition.check(5));
  threshold = 0;
  EXPECT_TRUE(condition.check(1));
}

TEST(LambdaConditionTest, LargeCaptureAndStdFunction) {
  std::string expected = "match";
  static LambdaCondition<const std::string &> boxed([expected](const std::string &value) { return value == expected; });
  EXPECT_TRUE(boxed.check(std::string("match")));
  EXPECT_FALSE(boxed.check(std::string("other")));

  std::function<bool()> fn = [] { return true; };
  static LambdaCondition<> from_function(std::move(fn));
  EXPECT_TRUE(from_function.check());
  LambdaCondition<> no_args([] { return false; });
  EXPECT_FALSE(no_args.check());
}

TEST(LambdaConditionTest, MutableLambdaToggles) {
  static LambdaCondition<> condition([state = false]() mutable { return state = !state; });
  EXPECT_TRUE(condition.check());
  EXPECT_FALSE(condition.check());
  EXPECT_TRUE(condition.check());
}

struct Ready {
  bool ready;
  bool is_ready() const { return this->ready; }
};

TEST(LambdaConditionTest, MemberFunctionPointer) {
  static LambdaCondition<const Ready *> cond(&Ready::is_ready);
  Ready yes{true};
  Ready no{false};
  EXPECT_TRUE(cond.check(&yes));
  EXPECT_FALSE(cond.check(&no));
}

// Arguments reach the callable as lvalues, so the constraint rejects an rvalue-reference parameter up front.
static_assert(!std::is_constructible_v<LambdaAction<int>, void (*)(int &&)>);

}  // namespace esphome::testing
