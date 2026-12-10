#pragma once

#include "esphome/components/sensor/sensor.h"
#include "../knx_hub.h"

namespace esphome::knx {

class KnxSensor final : public sensor::Sensor {
 public:
  explicit KnxSensor(Dpt dpt) : dpt_(dpt) {}

  void on_telegram(const Telegram &t) {
    float value;
    if (KnxHub::decode_value(t, this->dpt_, value))
      this->publish_state(value);
  }

 protected:
  Dpt dpt_;
};

}  // namespace esphome::knx
