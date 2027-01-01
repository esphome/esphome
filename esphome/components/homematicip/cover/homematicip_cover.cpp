#include "homematicip_cover.h"

#include <cmath>
#include <cstdlib>
#include <span>
#include <utility>

namespace esphome::homematicip {

static constexpr uint8_t COMMAND_SET_LEVELS = 0x86;
static constexpr uint8_t PARAMETER_LEVEL = 8;
static constexpr uint8_t LEVEL_OPEN = 200;      // In steps of 0.5 %
static constexpr uint8_t LEVEL_UNKNOWN = 0xFF;  // From the start of a calibration until it reaches an end
static constexpr int MAX_LEVEL_ERROR = 2;       // In all recordings, a move ended at most one step beside its target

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
  // Publishes nothing, as the device reports what it does
  const uint8_t channel = this->device_->command_channel();
  if (call.get_stop()) {
    this->device_->send_command({COMMAND_STOP, channel});
  } else if (const auto position = call.get_position(); position.has_value()) {
    const auto level = static_cast<uint8_t>(lroundf(*position * LEVEL_OPEN));
    // To close the slats, the device would move down again
    const uint8_t slats = level == LEVEL_OPEN ? LEVEL_OPEN : 0;
    this->device_->send_command({COMMAND_SET_LEVELS, channel, PARAMETER_LEVEL, level, PARAMETER_LEVEL, slats});
  }
}

bool HomematicIPCover::on_status(const Status &status) {
  const auto value = status.find(VALUE_TYPE_SHUTTER, this->device_->state_channel());
  const auto target = status.find(VALUE_TYPE_SHUTTER, this->device_->command_channel());
  if (status.is_waiting && status.is_reply()) {
    this->sent_level_ = LEVEL_UNKNOWN;  // This can be the answer to the command before it, which is not known here
  } else if (!status.command.empty() && !status.is_waiting) {
    const bool has_level = status.command[0] == COMMAND_SET_LEVELS && !status.message.empty();  // Else it was lost
    this->sent_level_ = has_level ? status.command[3] : LEVEL_UNKNOWN;
  }
  if (!value.empty() || !target.empty()) {
    // The state channel stops before the slats turn, but the other one does not
    const auto moves = [](std::span<const uint8_t> channel) {
      return !channel.empty() && (channel[2] & IS_MOVING) != 0;
    };
    const bool was_moving = std::exchange(this->is_moving_, moves(value) || moves(target));
    // A command is answered before the device reports that it moves, and it ends where the command said
    const bool is_started = this->is_moving_ && !was_moving;
    const bool is_stopped = !this->is_moving_ && was_moving && this->sent_level_ != LEVEL_UNKNOWN && !value.empty() &&
                            value[0] != LEVEL_UNKNOWN && std::abs(value[0] - this->sent_level_) > MAX_LEVEL_ERROR;
    if (status.is_new_report && (is_started || is_stopped)) {  // With its buttons
      this->sent_level_ = LEVEL_UNKNOWN;
      this->device_->drop_limited_command();
    }
  }
  if (!value.empty()) {
    this->position = value[0] == LEVEL_UNKNOWN ? POSITION_UNKNOWN : value[0] / static_cast<float>(LEVEL_OPEN);
    this->current_operation = (value[2] & IS_MOVING) == 0    ? cover::COVER_OPERATION_IDLE
                              : (value[2] & IS_OPENING) != 0 ? cover::COVER_OPERATION_OPENING
                                                             : cover::COVER_OPERATION_CLOSING;
    this->publish_state(false);
  }
  if (status.command.empty())
    return false;
  if (status.command[0] == COMMAND_CALIBRATE)  // Then only the state channel shows that it moves
    return value.empty() ? !status.message.empty() : (value[2] & IS_MOVING) == 0;
  // The answer to a move or a stop has only this channel, with the old target and maybe the old direction. So only the
  // moving flag counts, which is also set after a move to where the shutter already is.
  if (target.empty())  // Then it does not confirm the command either
    return !status.message.empty();
  const bool is_moving = (target[2] & IS_MOVING) != 0;
  return is_moving == (status.command[0] == COMMAND_STOP);
}

}  // namespace esphome::homematicip
