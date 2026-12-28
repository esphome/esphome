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

// Counts the copies that hold a payload at once; a move hands it over, like a std::string body
struct Body {
  static inline int live = 0;
  static inline int peak = 0;
  Body() { add(); }
  Body(const Body &other) : held(other.held) {
    if (this->held)
      add();
  }
  Body(Body &&other) noexcept : held(other.held) { other.held = false; }
  Body &operator=(const Body &) = delete;
  Body &operator=(Body &&) = delete;
  ~Body() {
    if (this->held)
      live--;
  }
  static void add() { peak = std::max(peak, ++live); }
  bool held{true};
};

template<typename T> class CountRunsAction : public Action<T> {
 public:
  void play(const T & /*x*/) override { this->runs++; }
  int runs{0};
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

template<typename T> class DelayActionCopyTest : public ::testing::Test {};
using BodyArgs = ::testing::Types<Body, const Body &, Body &>;
TYPED_TEST_SUITE(DelayActionCopyTest, BodyArgs);

TYPED_TEST(DelayActionCopyTest, HoldsOneCopyOfTheArgument) {
  DelayAction<TypeParam> delay;
  delay.set_delay([](TypeParam) -> uint32_t { return 1; });
  CountRunsAction<TypeParam> next;
  ActionList<TypeParam> list;
  list.add_action(&delay);
  list.add_action(&next);

  {
    Body arg;
    Body::peak = Body::live;
    list.play(arg);
  }
  // The caller's argument plus the one the delay keeps, never a third
  EXPECT_EQ(Body::peak, 2);
  EXPECT_EQ(Body::live, 1);
  esphome::delay(5);
  App.scheduler.call(millis());

  EXPECT_EQ(next.runs, 1);
  EXPECT_EQ(Body::live, 0);
  App.scheduler.trim_freelist();
}

}  // namespace esphome::core::testing
