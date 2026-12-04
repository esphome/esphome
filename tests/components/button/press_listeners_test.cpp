#include <gtest/gtest.h>

#include <algorithm>
#include <vector>

#include "esphome/components/button/button.h"
#include "esphome/core/helpers.h"

namespace esphome::button::testing {

static std::vector<int> events;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

class TestButton : public Button {
 public:
  // As generated setup() does: point the press callbacks at a constant block
  void install_listeners(ConstantCallbackBlock<void(), 1> &record) {
    record.manager = &this->press_callback_;
    callback_blocks_install(&record, 1);
  }

 protected:
  void press_action() override { events.push_back(0); }
};

static void on_press() { events.push_back(1); }

TEST(ButtonPress, PressRunsTheActionAndEveryListener) {
  ConstantCallbackBlock<void(), 1> block{
      nullptr, {CallbackBlockHeader::FLASH | 1u}, {{&callback_function_thunk<>, reinterpret_cast<void *>(&on_press)}}};
  TestButton button;
  button.install_listeners(block);
  events.clear();
  button.press();
  std::sort(events.begin(), events.end());
  EXPECT_EQ(events, (std::vector<int>{0, 1}));

  button.add_on_press_callback([]() { events.push_back(2); });
  button.add_on_press_callback([]() { events.push_back(3); });

  events.clear();
  button.press();
  std::sort(events.begin(), events.end());
  EXPECT_EQ(events, (std::vector<int>{0, 1, 2, 3}));
  EXPECT_EQ(block.header.word, CallbackBlockHeader::FLASH | 1u);
}

}  // namespace esphome::button::testing
