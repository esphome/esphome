#pragma once

#include "esphome/components/cover/cover.h"
#include "esphome/components/homematicip/homematicip.h"

namespace esphome::homematicip {

/// A shutter. The device works out its position from the time that it moves.
class HomematicIPCover final : public cover::Cover {
 public:
  explicit HomematicIPCover(Device *device) : device_(device) {}

  cover::CoverTraits get_traits() override;
  /// Moves to both ends to measure how long it takes.
  void calibrate();
  bool on_status(const Status &status);

 protected:
  void control(const cover::CoverCall &call) override;

  Device *const device_;
};

}  // namespace esphome::homematicip
