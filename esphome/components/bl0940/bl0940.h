#pragma once

#include <array>

#include "esphome/core/component.h"
#include "esphome/core/datatypes.h"
#include "esphome/core/defines.h"
#include "esphome/core/preferences.h"
#ifdef USE_BUTTON
#include "esphome/components/button/button.h"
#endif
#ifdef USE_BL0940_NUMBER
#include "esphome/components/number/number.h"
#endif
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/uart/uart.h"

namespace esphome::bl0940 {

// Caveat: All these values are big endian (low - middle - high)
struct DataPacket {
  uint8_t frame_header;    // Packet header (0x58 in EN docs, 0x55 in CN docs and Tasmota tests)
  uint24_le_t i_fast_rms;  // Fast RMS current
  uint24_le_t i_rms;       // RMS current
  uint24_t RESERVED0;      // Reserved
  uint24_le_t v_rms;       // RMS voltage
  uint24_t RESERVED1;      // Reserved
  int24_le_t watt;         // Active power (can be negative for bidirectional measurement)
  uint24_t RESERVED2;      // Reserved
  uint24_le_t cf_cnt;      // Energy pulse count
  uint24_t RESERVED3;      // Reserved
  uint16_le_t tps1;        // Internal temperature sensor 1
  uint8_t RESERVED4;       // Reserved (should be 0x00)
  uint16_le_t tps2;        // Internal temperature sensor 2
  uint8_t RESERVED5;       // Reserved (should be 0x00)
  uint8_t checksum;        // Packet checksum
} __attribute__((packed));

namespace testing {
class BL0940RecalibrateTest;
}  // namespace testing

class BL0940 final : public PollingComponent, public uart::UARTDevice {
 public:
  // Sensor setters
  SUB_SENSOR(voltage)
  SUB_SENSOR(current)
  SUB_SENSOR(power)  // Power sensor (can be negative for bidirectional)
  SUB_SENSOR(energy)

  // Temperature sensor setters
  SUB_SENSOR(internal_temperature)
  SUB_SENSOR(external_temperature)

  // Configuration setters
  void set_legacy_mode(bool enable) { this->legacy_mode_enabled_ = enable; }
  void set_read_command(uint8_t read_command) { this->read_command_ = read_command; }
  void set_write_command(uint8_t write_command) { this->write_command_ = write_command; }

  // Reference value setters (used for calibration and conversion)
  void set_current_reference(float current_ref) { this->current_reference_ = current_ref; }
  void set_energy_reference(float energy_ref) { this->energy_reference_ = energy_ref; }
  void set_power_reference(float power_ref) { this->power_reference_ = power_ref; }
  void set_voltage_reference(float voltage_ref) { this->voltage_reference_ = voltage_ref; }

#ifdef USE_BL0940_NUMBER
  // Calibration number setters (for Home Assistant number entities)
  SUB_NUMBER(current_calibration)
  SUB_NUMBER(voltage_calibration)
  SUB_NUMBER(power_calibration)
  SUB_NUMBER(energy_calibration)

  /// Control of the calibration numbers: publishes, stores and applies the value
  void apply_calibration(number::Number *number, float value);
  /// Loads and publishes the stored calibrations of the slots in slot_mask (bit 0 is current, in slot order)
  void restore_calibrations(uint8_t slot_mask);
#endif

  // Resets all calibration values to defaults
  void reset_calibration();

  // Core component methods
  void loop() override;
  void update() override;
  void setup() override;
  void dump_config() override;

 protected:
  // --- Internal state ---
  uint32_t prev_cf_cnt_ = 0;       // Previous energy pulse count (for energy calculation)
  float max_temperature_diff_{0};  // Max allowed temperature difference between two measurements (noise filter)

  // --- Reference values for conversion ---
  float power_reference_;        // Divider for raw power to get Watts
  float power_reference_cal_;    // Calibrated power reference
  float voltage_reference_;      // Divider for raw voltage to get Volts
  float voltage_reference_cal_;  // Calibrated voltage reference
  float current_reference_;      // Divider for raw current to get Amperes
  float current_reference_cal_;  // Calibrated current reference
  float energy_reference_;       // Divider for raw energy to get kWh
  float energy_reference_cal_;   // Calibrated energy reference

  // --- Home Assistant calibration values (multipliers, default 1) ---
  float current_cal_{1};
  float voltage_cal_{1};
  float power_cal_{1};
  float energy_cal_{1};

  // --- Protocol commands ---
  uint8_t read_command_;
  uint8_t write_command_;

  // --- Mode flags ---
  bool legacy_mode_enabled_ = true;

  // --- Methods ---
  // Converts packed temperature value to float and updates the sensor
  float update_temp_(sensor::Sensor *sensor, uint16_le_t packed_temperature) const;

  // Validates the checksum of a received data packet
  bool validate_checksum_(DataPacket *data);

  // Handles a received data packet
  void received_package_(DataPacket *data);

  // Calculates reference values for calibration and conversion
  float calculate_energy_reference_();
  float calculate_power_reference_();
  float calculate_calibration_value_(float state);

#ifdef USE_BL0940_NUMBER
  struct CalibrationSlot {
    number::Number *number;
    float *cal;
  };
  // Current, voltage, power and energy, in the order of calibration_prefs_
  std::array<CalibrationSlot, 4> calibration_slots_() {
    return {{{this->current_calibration_number_, &this->current_cal_},
             {this->voltage_calibration_number_, &this->voltage_cal_},
             {this->power_calibration_number_, &this->power_cal_},
             {this->energy_calibration_number_, &this->energy_cal_}}};
  }
  ESPPreferenceObject calibration_prefs_[4];
#endif

  // Recalculates all reference values after calibration changes
  void recalibrate_();

  friend class testing::BL0940RecalibrateTest;
};

#ifdef USE_BL0940_NUMBER
// Restores the calibrations at the priority and position the calibration number Components had, so ESP8266 and
// RP2040 preference slots and an on_boot number.set keep their order
class BL0940CalibrationRestore final : public Component {
 public:
  BL0940CalibrationRestore(BL0940 *hub, uint8_t slot_mask) : hub_(hub), slot_mask_(slot_mask) {}
  void setup() override { this->hub_->restore_calibrations(this->slot_mask_); }
  float get_setup_priority() const override { return setup_priority::HARDWARE; }

 protected:
  BL0940 *hub_;
  uint8_t slot_mask_;
};
#endif

}  // namespace esphome::bl0940
