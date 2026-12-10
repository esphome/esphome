#pragma once

#include "esphome/components/binary_sensor/binary_sensor.h"
#include "../knx_hub.h"

namespace esphome::knx {

class KnxBinarySensor final : public binary_sensor::BinarySensor {
 public:
  void on_telegram(const Telegram &t) {
    float value;
    if (KnxHub::decode_value(t, Dpt::DPT_1, value))
      this->publish_state(value != 0.0f);
  }
};

}  // namespace esphome::knx
