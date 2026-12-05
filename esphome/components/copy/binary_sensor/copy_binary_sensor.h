#pragma once

#include "esphome/core/component.h"
#include "esphome/components/binary_sensor/binary_sensor.h"

namespace esphome::copy {

class CopyBinarySensor final : public binary_sensor::BinarySensor, public Component {
  SUB_BINARY_SENSOR(source)

 public:
  void setup() override;
  void dump_config() override;
  /// From the source's listener block, which also runs before setup().
  void on_source_state(bool state) {
    if (this->is_ready())
      this->publish_state(state);
  }
};

}  // namespace esphome::copy
