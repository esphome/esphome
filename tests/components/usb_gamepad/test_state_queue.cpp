#include <gtest/gtest.h>

#include "esphome/components/usb_gamepad/state_queue.h"

namespace esphome::usb_gamepad::testing {

static GamepadState make_state(int16_t left_x, uint16_t buttons = 0) {
  GamepadState state;
  state.axes[0] = left_x;
  state.buttons = buttons;
  return state;
}

TEST(StateQueue, OldestFirst) {
  StateQueue queue;
  GamepadState state;
  EXPECT_FALSE(queue.pop(state));
  queue.push(make_state(1));
  queue.push(make_state(2));
  ASSERT_TRUE(queue.pop(state));
  EXPECT_EQ(state, make_state(1));
  ASSERT_TRUE(queue.pop(state));
  EXPECT_EQ(state, make_state(2));
  EXPECT_TRUE(queue.empty());
}

TEST(StateQueue, Clear) {
  StateQueue queue;
  queue.push(make_state(1));
  queue.clear();
  GamepadState state;
  EXPECT_TRUE(queue.empty());
  EXPECT_FALSE(queue.pop(state));
}

TEST(StateQueue, KeepsAShortPressWhenFull) {
  static constexpr uint16_t PRESSED = button_mask(Button::BUTTON_A);
  static constexpr int16_t LAST = 100;
  StateQueue queue;
  queue.push(make_state(0, PRESSED));
  for (int16_t i = 1; i <= LAST; i++)
    queue.push(make_state(i));

  GamepadState state;
  ASSERT_TRUE(queue.pop(state));
  EXPECT_EQ(state, make_state(0, PRESSED));
  // The newest movement stays
  for (int16_t i = LAST - static_cast<int16_t>(StateQueue::CAPACITY) + 2; i <= LAST; i++) {
    ASSERT_TRUE(queue.pop(state));
    EXPECT_EQ(state, make_state(i));
  }
  EXPECT_TRUE(queue.empty());
}

TEST(StateQueue, DropsTheOldestWhenEveryStateChangesAButton) {
  StateQueue queue;
  for (uint16_t i = 0; i <= StateQueue::CAPACITY; i++)
    queue.push(make_state(0, i));
  GamepadState state;
  for (uint16_t i = 1; i <= StateQueue::CAPACITY; i++) {
    ASSERT_TRUE(queue.pop(state));
    EXPECT_EQ(state.buttons, i);
  }
  EXPECT_TRUE(queue.empty());
}

}  // namespace esphome::usb_gamepad::testing
