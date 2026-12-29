#include "homematicip_cover.h"

#include <cmath>

namespace esphome::homematicip {

static constexpr uint8_t COMMAND_STOP = 3;
static constexpr uint8_t COMMAND_SET_LEVELS = 0x86;
static constexpr uint8_t PARAMETER_LEVEL = 8;
static constexpr uint8_t LEVEL_OPEN = 200;      // In steps of 0.5 %
static constexpr uint8_t LEVEL_UNKNOWN = 0xFF;  // While the device measures how long it takes to move

// The level, that of the slats, and flags
static constexpr uint8_t VALUE_TYPE_SHUTTER = 21;
static constexpr uint8_t IS_MOVING = 0x80;
static constexpr uint8_t IS_OPENING = 0x10;

cover::CoverTraits HomematicIPCover::get_traits() {
  cover::CoverTraits traits;
  traits.set_supports_position(true);
  traits.set_supports_stop(true);
  return traits;
}

void HomematicIPCover::control(const cover::CoverCall &call) {
  // Published when the device reports it
  const uint8_t channel = this->device_->command_channel();
  if (call.get_stop()) {
    this->device_->send_command({COMMAND_STOP, channel});
  } else if (const auto position = call.get_position(); position.has_value()) {
    const auto level = static_cast<uint8_t>(lroundf(*position * LEVEL_OPEN));
    this->device_->send_command({COMMAND_SET_LEVELS, channel, PARAMETER_LEVEL, level, PARAMETER_LEVEL, 0});
  }
}

bool HomematicIPCover::on_status(const Status &status) {
  const auto value = status.find(VALUE_TYPE_SHUTTER, this->device_->state_channel());
  if (!value.empty()) {
    if (value[0] != LEVEL_UNKNOWN)
      this->position = value[0] / static_cast<float>(LEVEL_OPEN);
    this->current_operation = (value[2] & IS_MOVING) == 0    ? cover::COVER_OPERATION_IDLE
                              : (value[2] & IS_OPENING) != 0 ? cover::COVER_OPERATION_OPENING
                                                             : cover::COVER_OPERATION_CLOSING;
    this->publish_state(false);
  }
  if (status.command.empty())
    return false;
  if (status.command[0] == COMMAND_CALIBRATE)  // Then only the state channel shows that it moves
    return value.empty() ? !status.message.empty() : (value[2] & IS_MOVING) == 0;
  // Its answer has only the other channel, with the target before the command and maybe the old direction. It says that
  // the shutter moves even if it is there already.
  const auto target = status.find(VALUE_TYPE_SHUTTER, this->device_->command_channel());
  if (target.empty())  // Then it does not confirm the command either
    return !status.message.empty();
  const bool is_moving = (target[2] & IS_MOVING) != 0;
  return is_moving == (status.command[0] == COMMAND_STOP);
}

}  // namespace esphome::homematicip
