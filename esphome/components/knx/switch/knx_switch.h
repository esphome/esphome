#pragma once

#include "esphome/components/switch/switch.h"
#include "esphome/core/helpers.h"
#include "../knx_hub.h"

namespace esphome::knx {

/// Controls a switching actuator elsewhere on KNX. To put a local switch on KNX, use `expose` on the hub.
class KnxSwitch final : public switch_::Switch, public Parented<KnxHub> {
 public:
  /// With optimistic, the state is published when the command is sent; otherwise it follows the
  /// telegrams on the state address.
  KnxSwitch(uint16_t address, bool optimistic) : address_(address), optimistic_(optimistic) {}

  void on_telegram(const Telegram &t) {
    float value;
    if (KnxHub::decode_value(t, Dpt::DPT_1, value))
      this->publish_state(value != 0.0f);
  }

 protected:
  void write_state(bool state) override {
    if (this->parent_->group_write(this->address_, Dpt::DPT_1, state ? 1.0f : 0.0f) && this->optimistic_)
      this->publish_state(state);
  }

  uint16_t address_;
  bool optimistic_;
};

}  // namespace esphome::knx
