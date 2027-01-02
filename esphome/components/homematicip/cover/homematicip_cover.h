#pragma once

#include <span>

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
  /// Whether it now moves away from where the last command sent it.
  bool is_turned_around_(std::span<const uint8_t> value) const;

  static constexpr uint8_t LEVEL_UNKNOWN = 0xFF;   // From the start of a calibration until it reaches an end
  static constexpr float POSITION_UNKNOWN = 0.5f;  // So that it can be opened and closed

  Device *const device_;
  bool is_moving_{false};              // As last reported, also by the answer to a move
  uint8_t sent_level_{LEVEL_UNKNOWN};  // Where the last command moves it, if anywhere
};

}  // namespace esphome::homematicip
