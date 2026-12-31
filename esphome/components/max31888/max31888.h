#pragma once

#include "esphome/core/component.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/one_wire/one_wire.h"

namespace esphome::max31888 {

class MAX31888Sensor final : public PollingComponent, public sensor::Sensor, public one_wire::OneWireDevice {
 public:
  void setup() override;
  void update() override;
  void dump_config() override;

 protected:
  bool send_checked_command_(uint8_t command);
  /// Reads the latest conversion from the FIFO; false when the bus or the checksum fails
  bool read_temperature_(int16_t &raw);
  /// Publish NAN for an update that cannot start. The flag is cleared after, so an automation cannot recurse.
  void abort_update_() {
    this->publish_state(NAN);
    this->updating_ = false;
  }

  bool reset_done_{false};
  bool updating_
      : 1 {false};  ///< From update() until the conversion time is over, also stops an automation from recursing
};

}  // namespace esphome::max31888
