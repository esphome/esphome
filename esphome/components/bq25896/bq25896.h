#pragma once

#include "esphome/components/i2c/i2c.h"
#include "esphome/core/component.h"
#include "esphome/core/defines.h"

#ifdef USE_BQ25896_SENSOR
#include "esphome/components/sensor/sensor.h"
#endif
#ifdef USE_TEXT_SENSOR
#include "esphome/components/text_sensor/text_sensor.h"
#include "esphome/core/progmem.h"
#endif
#include "esphome/core/helpers.h"

#include <array>

namespace esphome::bq25896 {

/// One configuration write, built by code generation into a PROGMEM table: the `mask` bits of `reg` become `value`
struct BQ25896RegisterWrite {
  uint8_t reg;
  uint8_t mask;
  uint8_t value;
};

// REG0B (system status) and REG0C (faults), read by every poll
using BQ25896StatusRegisters = std::array<uint8_t, 2>;

#ifdef USE_TEXT_SENSOR
// CHRG_STAT codes, then VBUS_STAT codes 0 to 2 and 7, then the name for undefined codes
PROGMEM_STRING_TABLE(BQ25896StatusStrings, "Not Charging", "Pre-charge", "Fast Charging", "Charge Done", "No Input",
                     "USB Host", "Adapter", "OTG", "Unknown");
static constexpr uint8_t BUS_STATUS_FIRST = 4;
static constexpr uint8_t STATUS_UNKNOWN = 8;

inline uint8_t charge_status_index(uint8_t system_status) { return (system_status >> 3) & 0x03; }

inline uint8_t bus_status_index(uint8_t system_status) {
  const uint8_t code = system_status >> 5;
  if (code <= 2)
    return BUS_STATUS_FIRST + code;
  return code == 7 ? BUS_STATUS_FIRST + 3 : STATUS_UNKNOWN;
}

/// Publishes string `index`, only on change
inline void publish_status_text(text_sensor::TextSensor *sensor, uint8_t &last, uint8_t index) {
  if (index == last)
    return;
  last = index;
  sensor->publish_state(BQ25896StatusStrings::get_progmem_str(index, STATUS_UNKNOWN));
}
#endif

class BQ25896Component final : public PollingComponent, public i2c::I2CDevice {
 public:
  /// `writes` points to `count` entries in PROGMEM
  BQ25896Component(const BQ25896RegisterWrite *writes, uint8_t count, bool watchdog)
      : writes_(writes), count_(count), watchdog_(watchdog) {}

  void setup() override;
  void dump_config() override;
  void update() override;

#ifdef USE_BQ25896_SENSOR
  SUB_SENSOR(battery_voltage)
  SUB_SENSOR(system_voltage)
  SUB_SENSOR(bus_voltage)
  SUB_SENSOR(charge_current)
#endif
#ifdef USE_BQ25896_STATUS_PUBLISHER
  HUB_PUBLISHER(status, const BQ25896StatusRegisters &)
  HUB_PUBLISHER(dump, const char *)
#endif

 protected:
  bool configure_();
  /// Reads and publishes the status and the ADC results, and restores the configuration after a charger reset
  void poll_();
#ifdef USE_BQ25896_SENSOR
  bool has_adc_sensor_() const {
    return this->battery_voltage_sensor_ != nullptr || this->system_voltage_sensor_ != nullptr ||
           this->bus_voltage_sensor_ != nullptr || this->charge_current_sensor_ != nullptr;
  }
#endif

  const BQ25896RegisterWrite *writes_;
  uint8_t count_;
  bool watchdog_;
  // A failed write leaves part of the configuration unset, so the next poll writes it all again
  bool rewrite_{false};
};

}  // namespace esphome::bq25896
