#include "homematicip_cover.h"

#include <cmath>
#include <cstdlib>

namespace esphome::homematicip {

static constexpr uint8_t COMMAND_STOP = 3;
static constexpr uint8_t COMMAND_SET_LEVELS = 0x86;
static constexpr uint8_t COMMAND_CALIBRATE = 0x87;
static constexpr uint8_t PARAMETER_LEVEL = 8;
static constexpr uint8_t PARAMETER_CALIBRATE = 6;
static constexpr uint8_t LEVEL_OPEN = 200;  // In steps of 0.5 %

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

void HomematicIPCover::calibrate() {
  this->device_->send_command({COMMAND_CALIBRATE, this->device_->state_channel(), PARAMETER_CALIBRATE, 1});
}

bool HomematicIPCover::on_status(const Status &status) {
  const auto value = status.find(VALUE_TYPE_SHUTTER, this->device_->state_channel());
  if (!value.empty()) {
    this->level_ = value[0];
    if (this->level_ != LEVEL_UNKNOWN)
      this->position = this->level_ / static_cast<float>(LEVEL_OPEN);
    this->current_operation = (value[2] & IS_MOVING) == 0    ? cover::COVER_OPERATION_IDLE
                              : (value[2] & IS_OPENING) != 0 ? cover::COVER_OPERATION_OPENING
                                                             : cover::COVER_OPERATION_CLOSING;
    this->publish_state(false);
  }
  if (status.command.empty())
    return false;
  if (status.command[0] == COMMAND_CALIBRATE)  // Only this channel shows that it moves then
    return value.empty() ? !status.message.empty() : (value[2] & IS_MOVING) == 0;
  // The answer to a command has only the other channel, and still the target before it, so only its flags tell whether
  // it was carried out. If the shutter has to turn around, they still have the old direction. The device reports its
  // level soon after.
  const auto target = status.find(VALUE_TYPE_SHUTTER, this->device_->command_channel());
  if (target.empty())  // Then it does not confirm the command either
    return !status.message.empty();
  const bool is_moving = (target[2] & IS_MOVING) != 0;
  if (status.command[0] == COMMAND_STOP)
    return is_moving;
  // It stands still, more than 1 % away
  return !is_moving && std::abs(this->level_ - status.command[3]) > 2;
}

}  // namespace esphome::homematicip
