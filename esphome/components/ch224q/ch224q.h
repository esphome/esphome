#pragma once

#include <span>

#include "esphome/components/i2c/i2c.h"
#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/core/helpers.h"
#ifdef USE_CH224Q_PREFERENCES
#include "esphome/core/preferences.h"
#endif
#ifdef USE_BINARY_SENSOR
#include "esphome/components/binary_sensor/binary_sensor.h"
#endif
#ifdef USE_SELECT
#include "esphome/components/select/select.h"
#endif
#ifdef USE_SENSOR
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/sensor/sensor_with_dedup.h"
#endif
#ifdef USE_TEXT_SENSOR
#include "esphome/components/text_sensor/text_sensor.h"
#endif

namespace esphome::ch224q {

// Bits of the status register: the protocols that completed a handshake with the source
static constexpr uint8_t STATUS_BC12 = 1 << 0;
static constexpr uint8_t STATUS_QC2 = 1 << 1;
static constexpr uint8_t STATUS_QC3 = 1 << 2;
static constexpr uint8_t STATUS_PD = 1 << 3;
static constexpr uint8_t STATUS_EPR = 1 << 4;

// A USB PD Source_Capabilities message: 2-byte header, then up to 7 power data objects (PDO) of 4 bytes
static constexpr size_t SOURCE_CAPS_SIZE = 2 + 7 * 4;
using SourceCaps = std::span<const uint8_t, SOURCE_CAPS_SIZE>;

// "3.3-16.0V 3.00A PPS, " for each object
static constexpr size_t CAPABILITIES_TEXT_SIZE = 7 * 22 + 1;

/// Number of power data objects, or 0 when `caps` holds no Source_Capabilities message.
uint8_t source_caps_count(SourceCaps caps);

/// Write the fixed and PPS supplies of the source as text; returns the length.
size_t format_source_caps(SourceCaps caps, char *buf, size_t size);

/// The chip does not measure VBUS, so work out the contract voltage in V from what it reports. 0 means unknown.
uint8_t contract_voltage(uint8_t status, uint8_t request, SourceCaps caps);

class CH224QComponent final : public PollingComponent, public i2c::I2CDevice {
 public:
  explicit CH224QComponent(uint8_t max_request) : max_request_(max_request) {}

  void setup() override;
  // Before on_boot automations, which may already request a voltage
  float get_setup_priority() const override { return setup_priority::IO; }
  void update() override;
  void dump_config() override;

  /// Request a voltage by its code in the voltage control register. Returns false if it was not written.
  bool request_voltage(uint8_t request);

#ifdef USE_BINARY_SENSOR
  SUB_BINARY_SENSOR(pd_active)
#endif
#ifdef USE_SELECT
  SUB_SELECT(voltage)
#endif
#ifdef USE_SENSOR
  SUB_SENSOR_WITH_DEDUP(voltage, uint8_t)
  SUB_SENSOR_WITH_DEDUP(current, float)
#endif
#ifdef USE_TEXT_SENSOR
  SUB_TEXT_SENSOR(protocol)
  SUB_TEXT_SENSOR(capabilities)
#endif
#ifdef USE_CH224Q_PREFERENCES
  void set_restore_voltage(bool restore) { this->restore_voltage_ = restore; }
#endif

 protected:
#ifdef USE_CH224Q_PREFERENCES
  /// Request the saved voltage; returns false to try again at the next update.
  bool restore_request_();

  ESPPreferenceObject pref_;
  bool restore_voltage_{false};
  bool restore_pending_{false};
#endif
  uint8_t max_request_;
#ifdef USE_TEXT_SENSOR
  uint8_t last_protocol_{0xFF};
#endif
};

}  // namespace esphome::ch224q
