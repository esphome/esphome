#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <string>
#include <thread>

#include "esphome/core/application.h"
#include "esphome/core/automation.h"
#include "esphome/core/base_automation.h"
#include "esphome/core/hal.h"
#include "esphome/core/string_ref.h"

namespace esphome::core::testing {

namespace {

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
  std::this_thread::sleep_for(std::chrono::milliseconds(5));
  App.scheduler.call(millis());

  EXPECT_EQ(next.runs, 1);
  EXPECT_EQ(next.text, "115200");
  EXPECT_EQ(next.index, 2u);
  EXPECT_FALSE(list.is_running());
  App.scheduler.trim_freelist();
}

}  // namespace esphome::core::testing
