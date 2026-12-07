#pragma once

// Datasheet: https://www.ti.com/lit/ds/symlink/bq27220.pdf
// Technical Reference Manual: https://www.ti.com/lit/ug/sluubd4a/sluubd4a.pdf

#include "esphome/components/i2c/i2c.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/core/component.h"

namespace esphome::bq27220 {

class BQ27220Component final : public PollingComponent, public i2c::I2CDevice {
  SUB_SENSORS((voltage, "Voltage"),                            //
              (current, "Current"),                            //
              (battery_level, "Battery Level"),                //
              (temperature, "Temperature"),                    //
              (remaining_capacity, "Remaining Capacity"),      //
              (full_charge_capacity, "Full Charge Capacity"),  //
              (time_to_empty, "Time To Empty"),                //
              (state_of_health, "State Of Health"))

 public:
  void setup() override;
  void update() override;
  void dump_config() override;

 protected:
  /// Read a standard command register and publish it through the sensor, if one is configured.
  /// A failed read publishes NAN and clears `ok`.
  template<typename F> void publish_(sensor::Sensor *sensor, uint8_t reg, bool &ok, F convert) {
    if (sensor == nullptr)
      return;
    uint16_t raw;
    if (!this->read_byte_16_le(reg, &raw)) {
      ok = false;
      sensor->publish_state(NAN);
      return;
    }
    sensor->publish_state(convert(raw));
  }
};

}  // namespace esphome::bq27220
