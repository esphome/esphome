#pragma once

#include "esphome/core/component.h"
#include "esphome/components/switch/switch.h"

namespace esphome::copy {

class CopySwitch final : public switch_::Switch, public Component {
  SUB_SWITCH(source)

 public:
  void setup() override;
  void dump_config() override;
  /// Called from the generated switch state dispatch of the source; setup() copies its state first.
  void on_source_state(bool state) {
    if (this->is_ready())
      this->publish_state(state);
  }

 protected:
  void write_state(bool state) override;
};

}  // namespace esphome::copy
