#pragma once

#include <algorithm>
#include <array>
#include <cstddef>

#include "gamepad.h"

namespace esphome::usb_gamepad {

/// The states the automations have not seen yet, oldest first. Not thread-safe.
class StateQueue {
 public:
  static constexpr size_t CAPACITY = 16;

  /// Always takes the state. Without room, the oldest state that only moved an axis goes, so that a short press of a
  /// button is not lost. A press can only be lost when every waiting state changes a button.
  void push(const GamepadState &state) {
    if (this->size_ == CAPACITY)
      this->remove_(this->find_expendable_(state));
    this->states_[this->size_++] = state;
  }

  /// False when nothing is waiting
  bool pop(GamepadState &state) {
    if (this->size_ == 0)
      return false;
    state = this->states_[0];
    this->remove_(0);
    return true;
  }

  void clear() { this->size_ = 0; }
  bool empty() const { return this->size_ == 0; }

 protected:
  /// The first state with the same buttons as the one after it, or else the oldest
  size_t find_expendable_(const GamepadState &newest) const {
    for (size_t i = 0; i < this->size_; i++) {
      const GamepadState &next = i + 1 < this->size_ ? this->states_[i + 1] : newest;
      if (this->states_[i].buttons == next.buttons)
        return i;
    }
    return 0;
  }

  void remove_(size_t index) {
    std::copy(this->states_.begin() + index + 1, this->states_.begin() + this->size_, this->states_.begin() + index);
    this->size_--;
  }

  std::array<GamepadState, CAPACITY> states_{};
  size_t size_{0};
};

}  // namespace esphome::usb_gamepad
