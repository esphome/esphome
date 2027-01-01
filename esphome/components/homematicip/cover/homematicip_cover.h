#pragma once

#include "esphome/components/cover/cover.h"
#include "esphome/components/homematicip/homematicip.h"

namespace esphome::homematicip {

/// A shutter. The device works out its position from the time that it moves.
class HomematicIPCover final : public cover::Cover {
 public:
  explicit HomematicIPCover(Device *device) : device_(device) { this->position = POSITION_UNKNOWN; }

  cover::CoverTraits get_traits() override;
  bool on_status(const Status &status);

 protected:
  void control(const cover::CoverCall &call) override;

  static constexpr float POSITION_UNKNOWN = 0.5f;  // So that it can be opened and closed

  Device *const device_;
  bool is_moving_{false};  // As last reported, also by the answer to a move
};

}  // namespace esphome::homematicip
