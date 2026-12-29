#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <string>

#include "esphome/core/application.h"
#include "esphome/core/automation.h"
#include "esphome/core/base_automation.h"
#include "esphome/core/hal.h"
#include "esphome/core/string_ref.h"

namespace esphome::core::testing {

namespace {

// Counts copies, and the most bodies holding a value at once; a move is free, like a std::string body
struct Body {
  static inline int copies = 0;
  static inline int live = 0;
  static inline int peak = 0;
  Body() { add_live(); }
  explicit Body(int value) : value(value) { add_live(); }
  Body(const Body &other) : value(other.value) {
    copies++;
    add_live();
  }
  Body(Body &&other) noexcept : value(other.value) { other.owns = false; }
  Body &operator=(const Body &) = delete;
  Body &operator=(Body &&) = delete;
  ~Body() {
    if (this->owns)
      live--;
  }
  static void add_live() { peak = std::max(peak, ++live); }
  int value{0};
  bool owns{true};
};

template<typename T> class RecordBodyAction : public Action<T> {
 public:
  void play(const T &x) override {
    this->value = x.value;
    this->runs++;
  }
  int value{0};
  int runs{0};
};

// A by-value argument is also copied once into TemplatableFn::value() for the delay itself
struct ByValue {
  using Arg = Body;
  static constexpr int COPIES = 2;
};
struct ByConstRef {
  using Arg = const Body &;
  static constexpr int COPIES = 1;
};
// A non-const reference still reaches the next action as an lvalue
struct ByRef {
  using Arg = Body &;
  static constexpr int COPIES = 1;
};

class RecordArgsAction : public Action<StringRef, size_t> {
 public:
  void play(const StringRef &x, const size_t &i) override {
    this->text = x.str();
    this->index = i;
    this->runs++;
  }
  std::string text;
  size_t index{0};
  int runs{0};
};

}  // namespace

TEST(DelayActionTest, PassesTheArgumentsOnAfterTheDelay) {
  DelayAction<StringRef, size_t> delay;
  delay.set_delay([](const StringRef &, const size_t &) -> uint32_t { return 1; });
  RecordArgsAction next;
  ActionList<StringRef, size_t> list;
  list.add_action(&delay);
  list.add_action(&next);

  list.play(StringRef("115200"), 2);
  EXPECT_EQ(next.runs, 0);
  esphome::delay(5);
  App.scheduler.call(millis());

  EXPECT_EQ(next.runs, 1);
  EXPECT_EQ(next.text, "115200");
  EXPECT_EQ(next.index, 2u);
  EXPECT_FALSE(list.is_running());
  App.scheduler.trim_freelist();
}

template<typename P> class DelayActionCopyTest : public ::testing::Test {};
using BodyArgs = ::testing::Types<ByValue, ByConstRef, ByRef>;
TYPED_TEST_SUITE(DelayActionCopyTest, BodyArgs);

TYPED_TEST(DelayActionCopyTest, CopiesTheArgumentOnceIntoTheDelay) {
  using Arg = typename TypeParam::Arg;
  DelayAction<Arg> delay;
  // By value on purpose: the lambda must match the delay's uint32_t (*)(Arg) function pointer type
  delay.set_delay([](Arg) -> uint32_t { return 1; });  // NOLINT(performance-unnecessary-value-param)
  RecordBodyAction<Arg> next;
  ActionList<Arg> list;
  list.add_action(&delay);
  list.add_action(&next);

  Body::copies = 0;
  Body::peak = 0;
  {
    Body arg{42};
    list.play(arg);
  }
  // Moving the timer callback into the scheduler must not copy the argument again
  EXPECT_EQ(Body::copies, TypeParam::COPIES);
  // The original and the captured copy; the copy for the delay's own value() is freed before the capture
  EXPECT_EQ(Body::peak, 2);
  esphome::delay(5);
  App.scheduler.call(millis());

  EXPECT_EQ(next.runs, 1);
  EXPECT_EQ(next.value, 42);
  EXPECT_EQ(Body::copies, TypeParam::COPIES);
  App.scheduler.trim_freelist();
}

// On a non-const reference the capture comes first, so a delay lambda that changes the argument does not change what
// the next action gets
TEST(DelayActionTest, DelayLambdaChangingAReferenceArgumentRunsAfterTheCapture) {
  DelayAction<Body &> delay;
  delay.set_delay([](Body &x) -> uint32_t {
    x.value = 7;
    return 1;
  });
  RecordBodyAction<Body &> next;
  ActionList<Body &> list;
  list.add_action(&delay);
  list.add_action(&next);

  Body arg{42};
  list.play(arg);
  esphome::delay(5);
  App.scheduler.call(millis());

  EXPECT_EQ(arg.value, 7);
  EXPECT_EQ(next.runs, 1);
  EXPECT_EQ(next.value, 42);
  App.scheduler.trim_freelist();
}

}  // namespace esphome::core::testing
