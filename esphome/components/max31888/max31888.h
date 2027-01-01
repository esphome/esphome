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
  /// Try this update again shortly (the bus was reserved by a conversion that needs the strong pull-up).
  void schedule_retry_();
  /// Read the temperature once the conversion is done; waits while the bus stays reserved.
  void complete_readout_();

  bool retry_scheduled_{false};
  bool readout_pending_{false};
};

}  // namespace esphome::max31888
