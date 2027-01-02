#pragma once

#include "esphome/components/i2c/i2c.h"
#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/core/helpers.h"
#ifdef USE_AXP2101_SENSOR
#include "esphome/components/sensor/sensor.h"
#endif
#ifdef USE_TEXT_SENSOR
#include "esphome/components/text_sensor/text_sensor.h"
#include "esphome/core/progmem.h"
#endif

#include <array>

namespace esphome::axp2101 {

// STATUS1 and STATUS2
using AXP2101StatusRegisters = std::array<uint8_t, 2>;

#ifdef USE_TEXT_SENSOR
// STATUS2[2:0]; the last two values are reserved
PROGMEM_STRING_TABLE(AXP2101ChargeStrings, "Trickle Charge", "Pre-Charge", "Constant Current", "Constant Voltage",
                     "Charge Done", "Not Charging", "Unknown", "Unknown");
#endif

/// Reads the battery and supply state of an X-Powers AXP2101. The output voltages and the charger are left alone.
class AXP2101Component final : public PollingComponent, public i2c::I2CDevice {
#ifdef USE_AXP2101_SENSOR
  SUB_SENSORS((battery_level, "Battery Level"), (battery_voltage, "Battery Voltage"), (vbus_voltage, "VBUS Voltage"),
              (internal_temperature, "Internal Temperature"))
#endif

 public:
  void setup() override;
  void update() override;
  void dump_config() override;

#ifdef USE_AXP2101_STATUS_PUBLISHER
  HUB_PUBLISHER(status, const AXP2101StatusRegisters &)
#endif

#ifdef USE_AXP2101_SENSOR
 protected:
  /// Returns false when a read failed
  bool publish_sensors_(const AXP2101StatusRegisters &status);
#endif
};

}  // namespace esphome::axp2101
