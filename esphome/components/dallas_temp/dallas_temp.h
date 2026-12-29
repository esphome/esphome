#pragma once

#include "esphome/core/component.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/one_wire/one_wire.h"

namespace esphome::dallas_temp {

class DallasTemperatureSensor final : public PollingComponent, public sensor::Sensor, public one_wire::OneWireDevice {
 public:
  void setup() override;
  void update() override;
  void dump_config() override;

  /// Set the resolution for this sensor.
  void set_resolution(uint8_t resolution) { this->resolution_ = resolution; }

 protected:
  uint8_t resolution_;
  uint8_t scratch_pad_[9] = {0};
  uint32_t copy_started_ms_{0};  ///< Start of the copy to the EEPROM, 0 if there was none
  bool configured_{false};
  bool updating_{false};  ///< From update() until the conversion is read, also stops an automation from recursing
  bool resolution_refused_{false};  ///< A write did not change the resolution, the next time it is given up
  bool store_pending_{false};       ///< The resolution was written, but not copied to the EEPROM yet

  /// Get the number of milliseconds we have to wait for the conversion phase.
  uint16_t millis_to_wait_for_conversion_() const;
  /// The DS18S20 has a fixed resolution and its own temperature format.
  bool is_ds18s20_() const;
  /// Get the resolution from the scratch pad that was read last.
  uint8_t sensor_resolution_() const;
  /// Set the resolution, as soon as the sensor answers and again if it was lost. Returns false to try again.
  bool configure_();
  /// Publish NAN for an update that cannot start. The flag is cleared after, so an automation cannot recurse.
  void abort_update_();
  void start_conversion_();
  /// Read the scratch pad and check its checksum.
  bool read_scratch_pad_();
  bool check_scratch_pad_();
  float get_temp_c_();
};

}  // namespace esphome::dallas_temp
