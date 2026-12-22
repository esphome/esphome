#pragma once

#include "esphome/components/switch/switch.h"

namespace esphome::opentherm {

// Holds a flag the hub reads when it builds a request
class OpenthermSwitch final : public switch_::Switch {
 protected:
  void write_state(bool state) override { this->publish_state(state); }
};

}  // namespace esphome::opentherm
