#include "homematicip_valve.h"

#include <cmath>
#include <utility>

#include "esphome/core/hal.h"

namespace esphome::homematicip {

static constexpr uint8_t VALUE_TYPE_LEVEL = 2;
static constexpr uint8_t LEVEL_OPEN = LEVEL_ON;
static constexpr uint8_t LEVEL_UNKNOWN = 0xFF;  // Until the device has measured how far it can move the valve
// A controller may set the same position all the time, so it is sent again only after a pause. A lost one can follow
// sooner, but only once while the device is out of reach. Together they are shorter than any close_after, also if the
// position has to wait for those of other valves.
static constexpr uint32_t REPEAT_MS = 4 * 60 * 1000;
static constexpr uint32_t RETRY_MS = 60 * 1000;

valve::ValveTraits HomematicIPValve::get_traits() {
  valve::ValveTraits traits;
  traits.set_supports_position(true);
  return traits;
}

void HomematicIPValve::control(const valve::ValveCall &call) {
  const auto position = call.get_position();
  if (!position.has_value() || std::isnan(*position))
    return;
  const auto level = static_cast<uint8_t>(lroundf(*position * LEVEL_OPEN));
  const uint32_t now = millis();
  if (level == this->level_ && now - this->set_at_ < (this->is_retry_ ? RETRY_MS : REPEAT_MS))
    return;
  this->level_ = level;
  this->set_at_ = now;
  this->is_retry_ = false;
  // Published when the device reports it. A closed valve needs no time after which it closes.
  this->device_->set_level(this->channel_, level, level != 0 ? this->duration_ : 0);
}

bool HomematicIPValve::on_status(const Status &status) {
  const auto value = status.find(VALUE_TYPE_LEVEL, this->channel_);
  const bool is_known = !value.empty() && value[0] != LEVEL_UNKNOWN;
  if (status.message.empty()) {
    this->set_at_ = millis();  // Also after a command to another valve, so that they do not try one after the other
    this->is_retry_ = !std::exchange(this->is_out_of_reach_, true);
  } else if (std::exchange(this->is_out_of_reach_, false)) {
    this->is_retry_ = true;
  }
  if (value.empty())
    return false;
  const float position = is_known ? value[0] / static_cast<float>(LEVEL_OPEN) : POSITION_UNKNOWN;
  if (position != this->position) {  // Each report has all valves, but on_open must only follow a change
    if (is_known && value[0] != this->level_)
      this->is_retry_ = true;  // Something else moved it
    this->position = position;
    this->publish_state(false);
  }
  return false;
}

}  // namespace esphome::homematicip
