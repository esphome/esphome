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
  bool configured_{false};
  bool eeprom_pending_{false};  ///< The resolution was sent, but not yet copied to the EEPROM

  /// Get the number of milliseconds we have to wait for the conversion phase.
  uint16_t millis_to_wait_for_conversion_() const;
  /// Set the resolution, once per boot and as soon as the sensor answers. Returns false to try again.
  bool configure_();
  /// Write the configuration byte and check it. Returns false on a bus error, but true if the sensor ignores the
  /// value, because it can still measure.
  bool write_resolution_(uint8_t config);
  void start_conversion_();
  bool read_scratch_pad_();
  bool check_scratch_pad_();
  float get_temp_c_();
};

}  // namespace esphome::dallas_temp
