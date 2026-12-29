#pragma once

#include "esphome/components/cover/cover.h"
#include "esphome/components/homematicip/homematicip.h"

namespace esphome::homematicip {

/// A shutter. The device works out its position from the time that it moves.
class HomematicIPCover final : public cover::Cover {
 public:
  explicit HomematicIPCover(Device *device) : device_(device) {
    this->position = 0.5f;  // Until the device reports it, so that it can be opened and closed
  }

  cover::CoverTraits get_traits() override;
  bool on_status(const Status &status);

 protected:
  void control(const cover::CoverCall &call) override;

  Device *const device_;
};

}  // namespace esphome::homematicip
