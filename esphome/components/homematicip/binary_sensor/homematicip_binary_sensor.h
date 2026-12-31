#pragma once

#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/homematicip/homematicip.h"

namespace esphome::homematicip {

static constexpr uint8_t VALUE_TYPE_OPENING = 2;  // 0 if it is closed
static constexpr uint8_t STATUS_LOW_BATTERY = 0x80;

// Both return false, as a contact gets no commands.

/// Publishes whether it is open. This is unknown when the device falls silent.
inline bool publish_opening(binary_sensor::BinarySensor *sensor, const Status &status, uint8_t channel) {
  const auto value = status.find(VALUE_TYPE_OPENING, channel);
  if (!value.empty()) {
    sensor->publish_state(value[0] != 0);
  } else if (status.message.empty()) {
    sensor->invalidate_state();
  }
  return false;
}

/// When the device falls silent, the last state stays, as a low battery may be the reason.
inline bool publish_low_battery(binary_sensor::BinarySensor *sensor, const Status &status) {
  if (!status.message.empty())
    sensor->publish_state((status.message[2] & STATUS_LOW_BATTERY) != 0);
  return false;
}

}  // namespace esphome::homematicip
