#include "light_switch.h"

namespace esphome::homematicip {

// The first payload byte
static constexpr uint8_t TYPE_COMMAND = 6;
static constexpr uint8_t TYPE_STATUS_REQUEST = 33;

static constexpr uint8_t COMMAND_SET_LEVEL = 2;
static constexpr uint8_t STATUS_CONFIRMS_COMMAND = 0x20;
static constexpr uint8_t STATUS_FORMAT_MASK = 0x03;
static constexpr uint8_t STATUS_FORMAT_ONE_TYPE = 2;

static constexpr uint8_t LEVEL_OFF = 0;
static constexpr uint8_t LEVEL_ON = 200;  // In steps of 0.5 %
static constexpr uint8_t VALUE_TYPE_BINARY = 8;
static constexpr uint8_t VALUE_ON_MASK = 0xC0;

// This channel reports the relay; commands go to the next one
static constexpr uint8_t CHANNEL_RELAY_STATE = 3;
static constexpr uint8_t CHANNEL_RELAY_COMMAND = 4;

void LightSwitch::set_relay(bool on) {
  this->target_ = on;
  this->request_(Task::TASK_COMMAND);
}

Message LightSwitch::make_message(Task task, uint8_t sequence) {
  if (task == Task::TASK_STATUS)
    return {TYPE_STATUS_REQUEST, sequence, CHANNEL_RELAY_STATE};
  this->sent_ = this->target_;
  return {TYPE_COMMAND, sequence, COMMAND_SET_LEVEL, CHANNEL_RELAY_COMMAND, this->sent_ ? LEVEL_ON : LEVEL_OFF};
}

// After the sequence number: flags, the signal strength at the device, then values. Each value has a type and a
// channel, and the flags say which of the two is given only once, before all values.
bool LightSwitch::receive_status(std::span<const uint8_t> status, Task task) {
  if (status.size() < 7)
    return false;
  // A late confirmation can be that of an earlier command
  const bool is_confirmed = task == Task::TASK_COMMAND && (status[2] & STATUS_CONFIRMS_COMMAND) != 0 &&
                            ((status[6] & VALUE_ON_MASK) != 0) == this->sent_;
  if ((status[2] & STATUS_FORMAT_MASK) != STATUS_FORMAT_ONE_TYPE || status[4] != VALUE_TYPE_BINARY)
    return is_confirmed;  // It does not contain the relay
  for (size_t i = 5; i + 1 < status.size(); i += 2) {
    if (status[i] == CHANNEL_RELAY_STATE) {
      PUBLISH_STATE(this->relay_switch_, (status[i + 1] & VALUE_ON_MASK) != 0);
      return is_confirmed || task == Task::TASK_STATUS;
    }
  }
  return is_confirmed;
}

}  // namespace esphome::homematicip
