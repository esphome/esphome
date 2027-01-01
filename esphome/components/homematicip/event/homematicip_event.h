#pragma once

#include "esphome/components/event/event.h"

namespace esphome::homematicip {

inline void trigger_button(event::Event *event, uint8_t channel, uint8_t pressed_channel, bool is_long) {
  if (pressed_channel == channel)
    event->trigger(is_long ? "long_press" : "press");
}

}  // namespace esphome::homematicip
