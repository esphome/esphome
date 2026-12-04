#pragma once

#include "esphome/core/component.h"
#include "esphome/components/switch/switch.h"

namespace esphome::copy {

class CopySwitch final : public switch_::Switch, public Component {
  SUB_SWITCH(source)

 public:
  void setup() override;
  void dump_config() override;
  /// Called from the source's generated state dispatch, also before setup(), which copies the state first;
  /// copies the source's current state.
  void on_source_state() {
    if (this->is_ready())
      this->publish_state(this->source_switch_->state);
  }

 protected:
  void write_state(bool state) override;
};

}  // namespace esphome::copy
