#include <gtest/gtest.h>

#include <vector>

#include "esphome/components/button/button.h"
#include "../listener_block_testing.h"

namespace esphome::button::testing {

using esphome::listener_testing::install_listener_block;
using esphome::listener_testing::listener_block;

static std::vector<int> events;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

class TestButton : public Button {
 public:
  // As generated setup() does: point the press callbacks at a constant block
  void install_listeners(FlashCallbackRecord<void(), 1> &block) {
    install_listener_block(this->press_callback_, block);
  }

 protected:
  void press_action() override { events.push_back(0); }
};

static void on_press() { events.push_back(1); }

TEST(ButtonPress, PressRunsTheActionAndEveryListener) {
  auto block = listener_block(&on_press);
  TestButton button;
  button.install_listeners(block);
  events.clear();
  button.press();
  EXPECT_EQ(events, (std::vector<int>{0, 1}));

  button.add_on_press_callback([]() { events.push_back(2); });
  button.add_on_press_callback([]() { events.push_back(3); });

  events.clear();
  button.press();
  // The action, then the flash listeners, then callbacks added at run time
  EXPECT_EQ(events, (std::vector<int>{0, 1, 2, 3}));
  EXPECT_EQ(block.header.size_and_flag, CallbackBlockHeader::FLASH | 1u);
}

}  // namespace esphome::button::testing
