#include "atm90e32.h"
#include <algorithm>
#include <cinttypes>
#include <cmath>
#include <cstring>
#include <numbers>
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/progmem.h"

namespace esphome::atm90e32 {

ESPHOME_LOG_TAG(TAG, "atm90e32");

static const LogString *offset_calibration_name(bool power_offsets) {
  return power_offsets ? LOG_STR("Power offset") : LOG_STR("Offset");
}

static uint32_t pref_hash(const char *prefix, const char *name_space) {
  auto hash = fnv1_hash(prefix);
  return fnv1_hash_extend(hash, name_space);
}

struct ResetFlagOnExit {
  bool &flag;
  bool armed{true};
  ~ResetFlagOnExit() {
    if (this->armed)
      this->flag = false;
  }
  void release() {
    this->flag = false;
    this->armed = false;
  }
};

static void set_calibration_saved(bool saved, bool &has_stored, bool &restored, bool (&mismatches)[3]) {
  has_stored = saved;
  restored = saved;
  for (bool &mismatch : mismatches)
    mismatch = false;
}

static constexpr uint32_t ROLLBACK_INTERVAL_ID = 0;
static constexpr uint32_t CLEAR_SYNC_INTERVAL_ID = 1;

void ATM90E32Component::publish_measurement_(sensor::Sensor *sensor, float value) {
  if (!this->calibration_busy_ && sensor != nullptr && !std::isnan(value))
    sensor->publish_state(value);
}

void ATM90E32Component::loop() {
  if (this->calibration_busy_ || this->poll_in_progress_ || this->spi_read_in_progress_)
    return;
  if (this->get_publish_interval_flag_()) {
    this->poll_in_progress_ = true;
    const ResetFlagOnExit poll{this->poll_in_progress_};
    this->set_publish_interval_flag_(false);
    for (uint8_t phase = 0; phase < 3 && !this->calibration_busy_; phase++) {
      if (this->phase_[phase].voltage_sensor_ != nullptr && !this->calibration_busy_)
        this->phase_[phase].voltage_ = this->get_phase_voltage_(phase);

      if (this->phase_[phase].current_sensor_ != nullptr && !this->calibration_busy_)
        this->phase_[phase].current_ = this->get_phase_current_(phase);

      if (this->phase_[phase].power_sensor_ != nullptr && !this->calibration_busy_)
        this->phase_[phase].active_power_ = this->get_phase_active_power_(phase);

      if (this->phase_[phase].power_factor_sensor_ != nullptr && !this->calibration_busy_)
        this->phase_[phase].power_factor_ = this->get_phase_power_factor_(phase);

      if (this->phase_[phase].reactive_power_sensor_ != nullptr && !this->calibration_busy_)
        this->phase_[phase].reactive_power_ = this->get_phase_reactive_power_(phase);

      if (this->phase_[phase].apparent_power_sensor_ != nullptr && !this->calibration_busy_)
        this->phase_[phase].apparent_power_ = this->get_phase_apparent_power_(phase);

      const float forward_energy =
          this->phase_[phase].forward_active_energy_sensor_ != nullptr && !this->calibration_busy_
              ? this->get_phase_forward_active_energy_(phase)
              : NAN;
      if (!std::isnan(forward_energy))
        this->phase_[phase].forward_active_energy_ = forward_energy;

      const float reverse_energy =
          this->phase_[phase].reverse_active_energy_sensor_ != nullptr && !this->calibration_busy_
              ? this->get_phase_reverse_active_energy_(phase)
              : NAN;
      if (!std::isnan(reverse_energy))
        this->phase_[phase].reverse_active_energy_ = reverse_energy;

      if (this->phase_[phase].phase_angle_sensor_ != nullptr && !this->calibration_busy_)
        this->phase_[phase].phase_angle_ = this->get_phase_angle_(phase);

      if (this->phase_[phase].harmonic_active_power_sensor_ != nullptr && !this->calibration_busy_)
        this->phase_[phase].harmonic_active_power_ = this->get_phase_harmonic_active_power_(phase);

      if (this->phase_[phase].peak_current_sensor_ != nullptr && !this->calibration_busy_)
        this->phase_[phase].peak_current_ = this->get_phase_peak_current_(phase);

      // Collect a phase's readings together before handing them to filters and callbacks.
      this->publish_measurement_(this->phase_[phase].voltage_sensor_, this->get_local_phase_voltage_(phase));

      this->publish_measurement_(this->phase_[phase].current_sensor_, this->get_local_phase_current_(phase));

      this->publish_measurement_(this->phase_[phase].power_sensor_, this->get_local_phase_active_power_(phase));

      this->publish_measurement_(this->phase_[phase].power_factor_sensor_, this->get_local_phase_power_factor_(phase));

      this->publish_measurement_(this->phase_[phase].reactive_power_sensor_,
                                 this->get_local_phase_reactive_power_(phase));

      this->publish_measurement_(this->phase_[phase].apparent_power_sensor_,
                                 this->get_local_phase_apparent_power_(phase));

      if (!std::isnan(forward_energy)) {
        this->publish_measurement_(this->phase_[phase].forward_active_energy_sensor_,
                                   this->get_local_phase_forward_active_energy_(phase));
      }

      if (!std::isnan(reverse_energy)) {
        this->publish_measurement_(this->phase_[phase].reverse_active_energy_sensor_,
                                   this->get_local_phase_reverse_active_energy_(phase));
      }

      this->publish_measurement_(this->phase_[phase].phase_angle_sensor_, this->get_local_phase_angle_(phase));

      this->publish_measurement_(this->phase_[phase].harmonic_active_power_sensor_,
                                 this->get_local_phase_harmonic_active_power_(phase));

      this->publish_measurement_(this->phase_[phase].peak_current_sensor_, this->get_local_phase_peak_current_(phase));
    }

    if (!this->calibration_busy_ && this->frequency_sensor_ != nullptr)
      this->publish_measurement_(this->frequency_sensor_, this->get_frequency_());
    if (!this->calibration_busy_ && this->chip_temperature_sensor_ != nullptr)
      this->publish_measurement_(this->chip_temperature_sensor_, this->get_chip_temperature_());
    if (!this->calibration_busy_ && this->poll_ok_)
      this->status_comm_result(true);
  }
}

void ATM90E32Component::update() {
  if (this->calibration_busy_ || this->poll_in_progress_ || this->spi_read_in_progress_)
    return;
  this->poll_in_progress_ = true;
  const ResetFlagOnExit poll{this->poll_in_progress_};
  this->set_publish_interval_flag_(false);
  this->poll_ok_ = true;
  if (!this->status_comm_check(this->read16_checked_(ATM90E32_REGISTER_METEREN) == 1))
    return;
#ifdef USE_TEXT_SENSOR
  if (!this->calibration_busy_)
    this->check_status_(true, true);
#endif
  if (!this->calibration_busy_)
    this->set_publish_interval_flag_(true);
}

void ATM90E32Component::get_cs_summary_(std::span<char, GPIO_SUMMARY_MAX_LEN> buffer) {
  this->cs_->dump_summary(buffer.data(), buffer.size());
}

const char *ATM90E32Component::get_calibration_id_() { return this->instance_id_; }

void ATM90E32Component::setup() {
  this->spi_setup();
  this->configure_chip_();
}

void ATM90E32Component::configure_chip_() {
  this->calibration_busy_ = true;
  const ResetFlagOnExit reservation{this->calibration_busy_};
  const char *cs = this->get_calibration_id_();
  char legacy_cs[GPIO_SUMMARY_MAX_LEN];
  this->get_cs_summary_(legacy_cs);
  const bool has_distinct_legacy_namespace = strcmp(cs, legacy_cs) != 0;

  uint16_t mmode0 = 0x87;  // 3P4W 50Hz

  if (line_freq_ == 60) {
    mmode0 |= 1 << 12;  // sets 12th bit to 1, 60Hz
  }

  if (current_phases_ == 2) {
    mmode0 |= 1 << 8;  // sets 8th bit to 1, 3P3W
    mmode0 |= 0 << 1;  // sets 1st bit to 0, phase b is not counted into the all-phase sum energy/power (P/Q/S)
  }

  this->write16_(ATM90E32_REGISTER_SOFTRESET, 0x789A, false);  // Perform soft reset
  delay(6);                                                    // Wait for the minimum 5ms + 1ms
  this->write16_(ATM90E32_REGISTER_CFGREGACCEN, 0x55AA);       // enable register config access
  if (!this->validate_spi_read_(0x55AA, "setup()")) {
    ESP_LOGW(TAG, "Could not initialize ATM90E32 IC, check SPI settings");
    this->mark_failed(LOG_STR(ESP_LOG_MSG_COMM_FAIL));
    return;
  }

  this->write16_(ATM90E32_REGISTER_METEREN, 0x0001);        // Enable Metering
  this->write16_(ATM90E32_REGISTER_SAGPEAKDETCFG, 0xFF3F);  // Peak Detector time (15:8) 255ms, Sag Period (7:0) 63ms
  this->write16_(ATM90E32_REGISTER_PLCONSTH, 0x0861);       // PL Constant MSB (default) = 140625000
  this->write16_(ATM90E32_REGISTER_PLCONSTL, 0xC468);       // PL Constant LSB (default)
  this->write16_(ATM90E32_REGISTER_ZXCONFIG, 0xD654);       // Zero crossing (ZX2, ZX1, ZX0) pin config
  this->write16_(ATM90E32_REGISTER_MMODE0, mmode0);         // Mode Config (frequency set in main program)
  this->write16_(ATM90E32_REGISTER_MMODE1, pga_gain_);      // PGA Gain Configuration for Current Channels
  this->write16_(ATM90E32_REGISTER_PSTARTTH, 0x1D4C);       // All Active Startup Power Threshold - 0.02A/0.00032 = 7500
  this->write16_(ATM90E32_REGISTER_QSTARTTH, 0x1D4C);       // All Reactive Startup Power Threshold - 50%
  this->write16_(ATM90E32_REGISTER_SSTARTTH, 0x1D4C);       // All Reactive Startup Power Threshold - 50%
  this->write16_(ATM90E32_REGISTER_PPHASETH, 0x02EE);       // Each Phase Active Phase Threshold - 0.002A/0.00032 = 750
  this->write16_(ATM90E32_REGISTER_QPHASETH, 0x02EE);       // Each phase Reactive Phase Threshold - 10%

  if (this->enable_offset_calibration_) {
    // Initialize flash storage for offset calibrations
    uint32_t o_hash = pref_hash("_offset_calibration_", cs);
    this->offset_pref_ = global_preferences->make_preference<OffsetCalibration[3]>(o_hash, true);
    ESPPreferenceObject legacy_offset_pref;
    if (has_distinct_legacy_namespace) {
      uint32_t legacy_o_hash = pref_hash("_offset_calibration_", legacy_cs);
      legacy_offset_pref = global_preferences->make_preference<OffsetCalibration[3]>(legacy_o_hash, true);
    }
    // Keep the allocation order for slot-based preference backends.
    uint32_t po_hash = pref_hash("_power_offset_calibration_", cs);
    this->power_offset_pref_ = global_preferences->make_preference<OffsetCalibration[3]>(po_hash, true);
    ESPPreferenceObject legacy_power_offset_pref;
    if (has_distinct_legacy_namespace) {
      uint32_t legacy_po_hash = pref_hash("_power_offset_calibration_", legacy_cs);
      legacy_power_offset_pref = global_preferences->make_preference<OffsetCalibration[3]>(legacy_po_hash, true);
    }
    this->restore_offset_calibrations_(OffsetCalibrationType::OFFSET_CALIBRATION_TYPE_VOLTAGE_CURRENT,
                                       legacy_offset_pref);
    this->restore_offset_calibrations_(OffsetCalibrationType::OFFSET_CALIBRATION_TYPE_POWER, legacy_power_offset_pref);
  } else {
    ESP_LOGI(TAG, "[CALIBRATION][%s] Power & Voltage/Current offset calibration is disabled. Using config file values.",
             cs);
    for (uint8_t phase = 0; phase < 3; ++phase) {
      this->write16_(this->voltage_offset_registers[phase],
                     static_cast<uint16_t>(this->offset_phase_[phase].first_offset));
      this->write16_(this->current_offset_registers[phase],
                     static_cast<uint16_t>(this->offset_phase_[phase].second_offset));
      this->write16_(this->power_offset_registers[phase],
                     static_cast<uint16_t>(this->power_offset_phase_[phase].first_offset));
      this->write16_(this->reactive_power_offset_registers[phase],
                     static_cast<uint16_t>(this->power_offset_phase_[phase].second_offset));
    }
  }

  if (this->enable_gain_calibration_) {
    // Initialize flash storage for gain calibration
    uint32_t g_hash = pref_hash("_gain_calibration_", cs);
    this->gain_calibration_pref_ = global_preferences->make_preference<GainCalibration[3]>(g_hash, true);
    ESPPreferenceObject legacy_gain_pref;
    if (has_distinct_legacy_namespace) {
      uint32_t legacy_g_hash = pref_hash("_gain_calibration_", legacy_cs);
      legacy_gain_pref = global_preferences->make_preference<GainCalibration[3]>(legacy_g_hash, true);
    }
    this->restore_gain_calibrations_(legacy_gain_pref);
  } else {
    ESP_LOGI(TAG, "[CALIBRATION][%s] Gain calibration is disabled. Using config file values.", cs);
    for (uint8_t phase = 0; phase < 3; ++phase) {
      this->gain_phase_[phase].voltage_gain = this->phase_[phase].voltage_gain_;
      this->gain_phase_[phase].current_gain = this->phase_[phase].ct_gain_;
    }
    this->write_gains_to_registers_();
  }

  this->write16_(ATM90E32_REGISTER_CFGREGACCEN, 0x55AA);
  this->write16_(ATM90E32_REGISTER_FREQHITH, this->frequency_high_threshold_);
  this->write16_(ATM90E32_REGISTER_FREQLOTH, this->frequency_low_threshold_);
  // SAGTH, OVTH and OITH were written with the gains, by write_gains_to_registers_().
  this->write16_(ATM90E32_REGISTER_CFGREGACCEN, 0x0000);  // end configuration
}

void ATM90E32Component::log_calibration_status_() {
  // Pending calibration tables contain temporary offsets, not verified restored values.
  if (this->calibration_busy_)
    return;
  this->calibration_busy_ = true;
  const ResetFlagOnExit reservation{this->calibration_busy_};
  const char *cs = this->get_calibration_id_();

  bool offset_mismatch = false;
  bool power_mismatch = false;
  bool gain_mismatch = false;

  for (uint8_t phase = 0; phase < 3; ++phase) {
    offset_mismatch |= this->offset_calibration_mismatch_[phase];
    power_mismatch |= this->power_offset_calibration_mismatch_[phase];
    gain_mismatch |= this->gain_calibration_mismatch_[phase];
  }

  if (offset_mismatch) {
    ESP_LOGW(TAG, "[CALIBRATION][%s] ", cs);
    ESP_LOGW(TAG,
             "[CALIBRATION][%s] ===================== Offset mismatch: using flash values =====================", cs);
    ESP_LOGW(TAG, "[CALIBRATION][%s] ------------------------------------------------------------------------------",
             cs);
    ESP_LOGW(TAG, "[CALIBRATION][%s] | Phase |   offset_voltage   |   offset_current   |", cs);
    ESP_LOGW(TAG, "[CALIBRATION][%s] |       |  config  |  flash  |  config  |  flash  |", cs);
    ESP_LOGW(TAG, "[CALIBRATION][%s] ------------------------------------------------------------------------------",
             cs);
    for (uint8_t phase = 0; phase < 3; ++phase) {
      ESP_LOGW(TAG, "[CALIBRATION][%s] |   %c   |  %6d  | %6d  |  %6d  | %6d  |", cs, 'A' + phase,
               this->config_offset_phase_[phase].first_offset, this->offset_phase_[phase].first_offset,
               this->config_offset_phase_[phase].second_offset, this->offset_phase_[phase].second_offset);
    }
    ESP_LOGW(TAG,
             "[CALIBRATION][%s] ===============================================================================", cs);
  }
  if (power_mismatch) {
    ESP_LOGW(TAG, "[CALIBRATION][%s] ", cs);
    ESP_LOGW(TAG,
             "[CALIBRATION][%s] ================= Power offset mismatch: using flash values =================", cs);
    ESP_LOGW(TAG, "[CALIBRATION][%s] ------------------------------------------------------------------------------",
             cs);
    ESP_LOGW(TAG, "[CALIBRATION][%s] | Phase | offset_active_power|offset_reactive_power|", cs);
    ESP_LOGW(TAG, "[CALIBRATION][%s] |       |  config  |  flash  |  config  |  flash  |", cs);
    ESP_LOGW(TAG, "[CALIBRATION][%s] ------------------------------------------------------------------------------",
             cs);
    for (uint8_t phase = 0; phase < 3; ++phase) {
      ESP_LOGW(TAG, "[CALIBRATION][%s] |   %c   |  %6d  | %6d  |  %6d  | %6d  |", cs, 'A' + phase,
               this->config_power_offset_phase_[phase].first_offset, this->power_offset_phase_[phase].first_offset,
               this->config_power_offset_phase_[phase].second_offset, this->power_offset_phase_[phase].second_offset);
    }
    ESP_LOGW(TAG,
             "[CALIBRATION][%s] ===============================================================================", cs);
  }
  if (gain_mismatch) {
    ESP_LOGW(TAG, "[CALIBRATION][%s] ", cs);
    ESP_LOGW(TAG,
             "[CALIBRATION][%s] ====================== Gain mismatch: using flash values =====================", cs);
    ESP_LOGW(TAG, "[CALIBRATION][%s] ------------------------------------------------------------------------------",
             cs);
    ESP_LOGW(TAG, "[CALIBRATION][%s] | Phase |    voltage_gain    |    current_gain    |", cs);
    ESP_LOGW(TAG, "[CALIBRATION][%s] |       |  config  |  flash  |  config  |  flash  |", cs);
    ESP_LOGW(TAG, "[CALIBRATION][%s] ------------------------------------------------------------------------------",
             cs);
    for (uint8_t phase = 0; phase < 3; ++phase) {
      ESP_LOGW(TAG, "[CALIBRATION][%s] |   %c   |  %6u  | %6u  |  %6u  | %6u  |", cs, 'A' + phase,
               this->config_gain_phase_[phase].voltage_gain, this->gain_phase_[phase].voltage_gain,
               this->config_gain_phase_[phase].current_gain, this->gain_phase_[phase].current_gain);
    }
    ESP_LOGW(TAG,
             "[CALIBRATION][%s] ===============================================================================", cs);
  }
  if (!this->enable_offset_calibration_) {
    ESP_LOGI(TAG, "[CALIBRATION][%s] Power & Voltage/Current offset calibration is disabled. Using config file values.",
             cs);
  } else if (this->restored_offset_calibration_ && !offset_mismatch) {
    ESP_LOGI(TAG, "[CALIBRATION][%s] ", cs);
    ESP_LOGI(TAG, "[CALIBRATION][%s] ============== Restored offset calibration from memory ==============", cs);
    ESP_LOGI(TAG, "[CALIBRATION][%s] --------------------------------------------------------------", cs);
    ESP_LOGI(TAG, "[CALIBRATION][%s] | Phase | offset_voltage | offset_current |", cs);
    ESP_LOGI(TAG, "[CALIBRATION][%s] --------------------------------------------------------------", cs);
    for (uint8_t phase = 0; phase < 3; phase++) {
      ESP_LOGI(TAG, "[CALIBRATION][%s] |   %c   |     %6d      |     %6d      |", cs, 'A' + phase,
               this->offset_phase_[phase].first_offset, this->offset_phase_[phase].second_offset);
    }
    ESP_LOGI(TAG, "[CALIBRATION][%s] ==============================================================\\n", cs);
  }

  if (this->restored_power_offset_calibration_ && !power_mismatch) {
    ESP_LOGI(TAG, "[CALIBRATION][%s] ", cs);
    ESP_LOGI(TAG, "[CALIBRATION][%s] ============ Restored power offset calibration from memory ============", cs);
    ESP_LOGI(TAG, "[CALIBRATION][%s] ---------------------------------------------------------------------", cs);
    ESP_LOGI(TAG, "[CALIBRATION][%s] | Phase | offset_active_power | offset_reactive_power |", cs);
    ESP_LOGI(TAG, "[CALIBRATION][%s] ---------------------------------------------------------------------", cs);
    for (uint8_t phase = 0; phase < 3; phase++) {
      ESP_LOGI(TAG, "[CALIBRATION][%s] |   %c   |       %6d        |        %6d        |", cs, 'A' + phase,
               this->power_offset_phase_[phase].first_offset, this->power_offset_phase_[phase].second_offset);
    }
    ESP_LOGI(TAG, "[CALIBRATION][%s] =====================================================================\n", cs);
  }
  if (this->enable_offset_calibration_) {
    if (this->restored_offset_calibration_) {
      ESP_LOGI(TAG, "[CALIBRATION][%s] Offset calibration restore verified.", cs);
    }
    if (this->restored_power_offset_calibration_) {
      ESP_LOGI(TAG, "[CALIBRATION][%s] Power offset calibration restore verified.", cs);
    }
  }
  if (!this->enable_gain_calibration_) {
    ESP_LOGI(TAG, "[CALIBRATION][%s] Gain calibration is disabled. Using config file values.", cs);
  } else if (this->restored_gain_calibration_ && !gain_mismatch) {
    ESP_LOGI(TAG, "[CALIBRATION][%s] ", cs);
    ESP_LOGI(TAG, "[CALIBRATION][%s] ============ Restoring saved gain calibrations to registers ============", cs);
    ESP_LOGI(TAG, "[CALIBRATION][%s] ---------------------------------------------------------------------", cs);
    ESP_LOGI(TAG, "[CALIBRATION][%s] | Phase | voltage_gain | current_gain |", cs);
    ESP_LOGI(TAG, "[CALIBRATION][%s] ---------------------------------------------------------------------", cs);
    for (uint8_t phase = 0; phase < 3; phase++) {
      ESP_LOGI(TAG, "[CALIBRATION][%s] |   %c   |    %6u    |    %6u    |", cs, 'A' + phase,
               this->gain_phase_[phase].voltage_gain, this->gain_phase_[phase].current_gain);
    }
    ESP_LOGI(TAG, "[CALIBRATION][%s] =====================================================================\\n", cs);
    ESP_LOGI(TAG, "[CALIBRATION][%s] Gain calibration loaded and verified successfully.\n", cs);
  }
  this->calibration_message_printed_ = true;
}

void ATM90E32Component::dump_config() {
  ESP_LOGCONFIG("", "ATM90E32:");
  LOG_PIN("  CS Pin: ", this->cs_);
  LOG_UPDATE_INTERVAL(this);
  LOG_SENSOR("  ", "Voltage A", this->phase_[PHASEA].voltage_sensor_);
  LOG_SENSOR("  ", "Current A", this->phase_[PHASEA].current_sensor_);
  LOG_SENSOR("  ", "Power A", this->phase_[PHASEA].power_sensor_);
  LOG_SENSOR("  ", "Reactive Power A", this->phase_[PHASEA].reactive_power_sensor_);
  LOG_SENSOR("  ", "Apparent Power A", this->phase_[PHASEA].apparent_power_sensor_);
  LOG_SENSOR("  ", "PF A", this->phase_[PHASEA].power_factor_sensor_);
  LOG_SENSOR("  ", "Active Forward Energy A", this->phase_[PHASEA].forward_active_energy_sensor_);
  LOG_SENSOR("  ", "Active Reverse Energy A", this->phase_[PHASEA].reverse_active_energy_sensor_);
  LOG_SENSOR("  ", "Harmonic Power A", this->phase_[PHASEA].harmonic_active_power_sensor_);
  LOG_SENSOR("  ", "Phase Angle A", this->phase_[PHASEA].phase_angle_sensor_);
  LOG_SENSOR("  ", "Peak Current A", this->phase_[PHASEA].peak_current_sensor_);
  LOG_SENSOR("  ", "Voltage B", this->phase_[PHASEB].voltage_sensor_);
  LOG_SENSOR("  ", "Current B", this->phase_[PHASEB].current_sensor_);
  LOG_SENSOR("  ", "Power B", this->phase_[PHASEB].power_sensor_);
  LOG_SENSOR("  ", "Reactive Power B", this->phase_[PHASEB].reactive_power_sensor_);
  LOG_SENSOR("  ", "Apparent Power B", this->phase_[PHASEB].apparent_power_sensor_);
  LOG_SENSOR("  ", "PF B", this->phase_[PHASEB].power_factor_sensor_);
  LOG_SENSOR("  ", "Active Forward Energy B", this->phase_[PHASEB].forward_active_energy_sensor_);
  LOG_SENSOR("  ", "Active Reverse Energy B", this->phase_[PHASEB].reverse_active_energy_sensor_);
  LOG_SENSOR("  ", "Harmonic Power B", this->phase_[PHASEB].harmonic_active_power_sensor_);
  LOG_SENSOR("  ", "Phase Angle B", this->phase_[PHASEB].phase_angle_sensor_);
  LOG_SENSOR("  ", "Peak Current B", this->phase_[PHASEB].peak_current_sensor_);
  LOG_SENSOR("  ", "Voltage C", this->phase_[PHASEC].voltage_sensor_);
  LOG_SENSOR("  ", "Current C", this->phase_[PHASEC].current_sensor_);
  LOG_SENSOR("  ", "Power C", this->phase_[PHASEC].power_sensor_);
  LOG_SENSOR("  ", "Reactive Power C", this->phase_[PHASEC].reactive_power_sensor_);
  LOG_SENSOR("  ", "Apparent Power C", this->phase_[PHASEC].apparent_power_sensor_);
  LOG_SENSOR("  ", "PF C", this->phase_[PHASEC].power_factor_sensor_);
  LOG_SENSOR("  ", "Active Forward Energy C", this->phase_[PHASEC].forward_active_energy_sensor_);
  LOG_SENSOR("  ", "Active Reverse Energy C", this->phase_[PHASEC].reverse_active_energy_sensor_);
  LOG_SENSOR("  ", "Harmonic Power C", this->phase_[PHASEC].harmonic_active_power_sensor_);
  LOG_SENSOR("  ", "Phase Angle C", this->phase_[PHASEC].phase_angle_sensor_);
  LOG_SENSOR("  ", "Peak Current C", this->phase_[PHASEC].peak_current_sensor_);
  LOG_SENSOR("  ", "Frequency", this->frequency_sensor_);
  LOG_SENSOR("  ", "Chip Temp", this->chip_temperature_sensor_);
  if (this->restored_offset_calibration_ || this->restored_power_offset_calibration_ ||
      this->restored_gain_calibration_ || !this->enable_offset_calibration_ || !this->enable_gain_calibration_) {
    this->log_calibration_status_();
  }
}

float ATM90E32Component::get_setup_priority() const { return setup_priority::IO; }

// R/C registers can only be cleared after the LastSPIData register is updated (register 78H)
// Peakdetect period: 05H. Bit 15:8 are PeakDet_period in ms. 7:0 are Sag_period
// Default is 143FH (20ms, 63ms)
uint16_t ATM90E32Component::read16_(uint16_t a_register) {
  this->enable();
  delay_microseconds_safe(1);  // min delay between CS low and first SCK is 200ns - 1us is plenty
  uint8_t addrh = (1 << 7) | ((a_register >> 8) & 0x03);
  uint8_t addrl = (a_register & 0xFF);
  uint8_t data[4] = {addrh, addrl, 0x00, 0x00};
  this->transfer_array(data, 4);
  uint16_t output = encode_uint16(data[2], data[3]);
  delay_microseconds_safe(1);  // allow the last clock to propagate before releasing CS
  this->disable();
  delay_microseconds_safe(1);  // meet minimum CS high time before next transaction
  return output;
}

int32_t ATM90E32Component::read16_checked_(uint16_t a_register, bool read_clear) {
  // SPI backend logs can call back into this meter before LastSPIData is captured.
  if (this->spi_read_in_progress_)
    return -1;
  this->spi_read_in_progress_ = true;
  ResetFlagOnExit reservation{this->spi_read_in_progress_};
  // MeterEn reads 1 while polling. Verify the echo before reading a register that clears on read.
  if (read_clear &&
      (this->read16_(ATM90E32_REGISTER_METEREN) != 1 || this->read16_(ATM90E32_REGISTER_LASTSPIDATA) != 1)) {
    reservation.release();
    this->poll_ok_ = false;
    this->status_set_warning();
    ESP_LOGW(TAG, "Could not verify LastSPIData before reading energy register 0x%04X", a_register);
    return -1;
  }
  // Capture LastSPIData before emitting the ATM90E32 read diagnostic.
  const uint16_t value = this->read16_(a_register);
  const uint16_t last = this->read16_(ATM90E32_REGISTER_LASTSPIDATA);
  reservation.release();
  if (last != value) {
    // A missed address leaves the previous transaction in LastSPIData, even when repeated reads agree.
    this->poll_ok_ = false;
    this->status_set_warning();
    ESP_LOGW(TAG, "SPI read mismatch: expected 0x%04X, got 0x%04X", value, last);
    return -1;
  }
  ESP_LOGVV(TAG, "read16_ 0x%04" PRIX16 " output 0x%04" PRIX16, a_register, value);
  return value;
}

bool ATM90E32Component::read32_(uint16_t addr_h, uint16_t addr_l, int32_t &value) {
  const int32_t val_h = this->read16_checked_(addr_h);
  if (val_h < 0)
    return false;
  const int32_t val_l = this->read16_checked_(addr_l);
  if (val_l < 0)
    return false;
  value = static_cast<int32_t>((static_cast<uint32_t>(val_h) << 16) | val_l);

  ESP_LOGVV(TAG,
            "read32_ addr_h 0x%04" PRIX16 " val_h 0x%04" PRIX16 " addr_l 0x%04" PRIX16 " val_l 0x%04" PRIX16
            " = %" PRId32,
            addr_h, static_cast<uint16_t>(val_h), addr_l, static_cast<uint16_t>(val_l), value);

  return true;
}

void ATM90E32Component::write16_(uint16_t a_register, uint16_t val, bool validate) {
  ESP_LOGVV(TAG, "write16_ 0x%04" PRIX16 " val 0x%04" PRIX16, a_register, val);
  uint8_t addrh = ((a_register >> 8) & 0x03);
  uint8_t addrl = (a_register & 0xFF);
  uint8_t data[4] = {addrh, addrl, uint8_t((val >> 8) & 0xFF), uint8_t(val & 0xFF)};
  this->enable();
  delay_microseconds_safe(1);  // ensure CS setup time
  this->write_array(data, 4);
  delay_microseconds_safe(1);  // allow clock to settle before raising CS
  this->disable();
  delay_microseconds_safe(1);  // ensure minimum CS high time
  if (validate)
    this->validate_spi_read_(val, "write16()");
}

float ATM90E32Component::get_local_phase_voltage_(uint8_t phase) { return this->phase_[phase].voltage_; }

float ATM90E32Component::get_local_phase_current_(uint8_t phase) { return this->phase_[phase].current_; }

float ATM90E32Component::get_local_phase_active_power_(uint8_t phase) { return this->phase_[phase].active_power_; }

float ATM90E32Component::get_local_phase_reactive_power_(uint8_t phase) { return this->phase_[phase].reactive_power_; }

float ATM90E32Component::get_local_phase_apparent_power_(uint8_t phase) { return this->phase_[phase].apparent_power_; }

float ATM90E32Component::get_local_phase_power_factor_(uint8_t phase) { return this->phase_[phase].power_factor_; }

float ATM90E32Component::get_local_phase_forward_active_energy_(uint8_t phase) {
  return this->phase_[phase].forward_active_energy_;
}

float ATM90E32Component::get_local_phase_reverse_active_energy_(uint8_t phase) {
  return this->phase_[phase].reverse_active_energy_;
}

float ATM90E32Component::get_local_phase_angle_(uint8_t phase) { return this->phase_[phase].phase_angle_; }

float ATM90E32Component::get_local_phase_harmonic_active_power_(uint8_t phase) {
  return this->phase_[phase].harmonic_active_power_;
}

float ATM90E32Component::get_local_phase_peak_current_(uint8_t phase) { return this->phase_[phase].peak_current_; }

float ATM90E32Component::get_phase_voltage_(uint8_t phase) {
  const int32_t voltage = this->read16_checked_(ATM90E32_REGISTER_URMS + phase);
  if (voltage < 0)
    return NAN;
  return (float) voltage / 100;
}

float ATM90E32Component::get_phase_voltage_avg_(uint8_t phase) {
  const uint8_t reads = 10;
  uint32_t accumulation = 0;
  for (uint8_t i = 0; i < reads; i++) {
    const int32_t voltage = this->read16_checked_(ATM90E32_REGISTER_URMS + phase);
    if (voltage < 0)
      return NAN;
    accumulation += voltage;
  }
  const uint16_t voltage = accumulation / reads;
  return (float) voltage / 100;
}

float ATM90E32Component::get_phase_current_avg_(uint8_t phase) {
  const uint8_t reads = 10;
  uint32_t accumulation = 0;
  for (uint8_t i = 0; i < reads; i++) {
    const int32_t current = this->read16_checked_(ATM90E32_REGISTER_IRMS + phase);
    if (current < 0)
      return NAN;
    accumulation += current;
  }
  const uint16_t current = accumulation / reads;
  return (float) current / 1000;
}

float ATM90E32Component::get_phase_current_(uint8_t phase) {
  const int32_t current = this->read16_checked_(ATM90E32_REGISTER_IRMS + phase);
  if (current < 0)
    return NAN;
  return (float) current / 1000;
}

float ATM90E32Component::get_phase_active_power_(uint8_t phase) {
  int32_t val;
  if (!this->read32_(ATM90E32_REGISTER_PMEAN + phase, ATM90E32_REGISTER_PMEANLSB + phase, val))
    return NAN;
  return val * 0.00032f;
}

float ATM90E32Component::get_phase_reactive_power_(uint8_t phase) {
  int32_t val;
  if (!this->read32_(ATM90E32_REGISTER_QMEAN + phase, ATM90E32_REGISTER_QMEANLSB + phase, val))
    return NAN;
  return val * 0.00032f;
}

float ATM90E32Component::get_phase_apparent_power_(uint8_t phase) {
  int32_t val;
  if (!this->read32_(ATM90E32_REGISTER_SMEAN + phase, ATM90E32_REGISTER_SMEANLSB + phase, val))
    return NAN;
  return val * 0.00032f;
}

float ATM90E32Component::get_phase_power_factor_(uint8_t phase) {
  const int32_t powerfactor = this->read16_checked_(ATM90E32_REGISTER_PFMEAN + phase);
  if (powerfactor < 0)
    return NAN;
  return (float) ((int16_t) powerfactor) / 1000;  // make it signed again
}

float ATM90E32Component::get_phase_forward_active_energy_(uint8_t phase) {
  const int32_t val = this->read16_checked_(ATM90E32_REGISTER_APENERGY + phase, true);
  if (val < 0)
    return NAN;
  if ((UINT32_MAX - this->phase_[phase].cumulative_forward_active_energy_) > val) {
    this->phase_[phase].cumulative_forward_active_energy_ += val;
  } else {
    this->phase_[phase].cumulative_forward_active_energy_ = val;
  }
  // 0.01CF resolution = 0.003125 Wh per count
  return ((float) this->phase_[phase].cumulative_forward_active_energy_ * (10.0f / 3200.0f));
}

float ATM90E32Component::get_phase_reverse_active_energy_(uint8_t phase) {
  const int32_t val = this->read16_checked_(ATM90E32_REGISTER_ANENERGY + phase, true);
  if (val < 0)
    return NAN;
  if (UINT32_MAX - this->phase_[phase].cumulative_reverse_active_energy_ > val) {
    this->phase_[phase].cumulative_reverse_active_energy_ += val;
  } else {
    this->phase_[phase].cumulative_reverse_active_energy_ = val;
  }
  // 0.01CF resolution = 0.003125 Wh per count
  return ((float) this->phase_[phase].cumulative_reverse_active_energy_ * (10.0f / 3200.0f));
}

float ATM90E32Component::get_phase_harmonic_active_power_(uint8_t phase) {
  int32_t val;
  if (!this->read32_(ATM90E32_REGISTER_PMEANH + phase, ATM90E32_REGISTER_PMEANHLSB + phase, val))
    return NAN;
  return val * 0.00032f;
}

float ATM90E32Component::get_phase_angle_(uint8_t phase) {
  const int32_t raw = this->read16_checked_(ATM90E32_REGISTER_PANGLE + phase);
  if (raw < 0)
    return NAN;
  float val = raw / 10.0f;
  return (val > 180.0f) ? val - 360.0f : val;
}

float ATM90E32Component::get_phase_peak_current_(uint8_t phase) {
  const int32_t raw = this->read16_checked_(ATM90E32_REGISTER_IPEAK + phase);
  if (raw < 0)
    return NAN;
  int16_t val = static_cast<int16_t>(raw);
  if (!this->peak_current_signed_)
    val = std::abs(val);
  // phase register * phase current gain value  / 1000 * 2^13
  return (val * this->phase_[phase].ct_gain_ / 8192000.0);
}

float ATM90E32Component::get_frequency_() {
  const int32_t freq = this->read16_checked_(ATM90E32_REGISTER_FREQ);
  if (freq < 0)
    return NAN;
  return (float) freq / 100;
}

float ATM90E32Component::get_chip_temperature_() {
  const int32_t ctemp = this->read16_checked_(ATM90E32_REGISTER_TEMP);
  if (ctemp < 0)
    return NAN;
  return (float) ctemp;
}

void ATM90E32Component::press_calibration_button(EntityBase *entity, void (ATM90E32Component::*action)(),
                                                 const LogString *hint, const LogString *hint2) {
  if (!this->begin_calibration_action_())
    return;
  {
    const ResetFlagOnExit reservation{this->calibration_busy_};
    ESP_LOGI(TAG, "%s", LOG_STR_ARG(entity->get_log_name()));
    if (hint != nullptr) {
      ESP_LOGI(TAG, "%s", LOG_STR_ARG(hint));
    }
    if (hint2 != nullptr) {
      ESP_LOGI(TAG, "%s", LOG_STR_ARG(hint2));
    }
  }
  (this->*action)();
}

bool ATM90E32Component::begin_calibration_action_() {
  if (this->spi_read_in_progress_)
    return false;
  if (this->is_failed()) {
    ESP_LOGW(TAG, "[CALIBRATION][%s] Component failed; calibration action unavailable", this->get_calibration_id_());
    return false;
  }
  if (this->calibration_busy_) {
    ESP_LOGW(TAG, "[CALIBRATION][%s] Calibration in progress; try again shortly", this->get_calibration_id_());
    return false;
  }
  this->calibration_busy_ = true;
  this->poll_ok_ = false;
  this->set_publish_interval_flag_(false);
  return true;
}

bool ATM90E32Component::calibration_storage_known_(bool preference_unknown, const LogString *name) {
  if (!preference_unknown)
    return true;
  ESP_LOGE(TAG,
           "[CALIBRATION][%s] Stored %s calibration is unavailable; refusing to overwrite it. "
           "Clear it before saving. Enable the matching Clear button if it is disabled.",
           this->get_calibration_id_(), LOG_STR_ARG(name));
  return false;
}

void ATM90E32Component::run_gain_calibrations() {
  if (!this->begin_calibration_action_())
    return;
  ResetFlagOnExit reservation{this->calibration_busy_};
  const char *cs = this->get_calibration_id_();
  if (!this->enable_gain_calibration_) {
    ESP_LOGW(TAG, "[CALIBRATION][%s] Gain calibration is disabled! Enable it first with enable_gain_calibration: true",
             cs);
    return;
  }

  if (!this->calibration_storage_known_(this->gain_preference_unknown_ && !this->has_stored_gain_calibration_,
                                        LOG_STR("gain")))
    return;

  float ref_voltages[3] = {
      this->get_reference_voltage(0),
      this->get_reference_voltage(1),
      this->get_reference_voltage(2),
  };
  float ref_currents[3] = {this->get_reference_current(0), this->get_reference_current(1),
                           this->get_reference_current(2)};

  ESP_LOGI(TAG, "[CALIBRATION][%s] ", cs);
  ESP_LOGI(TAG, "[CALIBRATION][%s] ========================= Gain Calibration  =========================", cs);
  ESP_LOGI(TAG, "[CALIBRATION][%s] ---------------------------------------------------------------------", cs);
  ESP_LOGI(
      TAG,
      "[CALIBRATION][%s] | Phase | V_meas (V) | I_meas (A) | V_ref | I_ref  | V_gain (old→new) | I_gain (old→new) |",
      cs);
  ESP_LOGI(TAG, "[CALIBRATION][%s] ---------------------------------------------------------------------", cs);

  GainCalibration gains[3] = {this->gain_phase_[0], this->gain_phase_[1], this->gain_phase_[2]};

  for (uint8_t phase = 0; phase < 3; phase++) {
    float measured_voltage = this->get_phase_voltage_avg_(phase);
    float measured_current = this->get_phase_current_avg_(phase);

    float ref_voltage = ref_voltages[phase];
    float ref_current = ref_currents[phase];

    const int32_t current_voltage_gain = this->read16_checked_(voltage_gain_registers[phase]);
    const int32_t current_current_gain = this->read16_checked_(current_gain_registers[phase]);
    if (!std::isfinite(measured_voltage) || !std::isfinite(measured_current) || !std::isfinite(ref_voltage) ||
        !std::isfinite(ref_current) || current_voltage_gain < 0 || current_current_gain < 0) {
      ESP_LOGE(TAG, "[CALIBRATION][%s] Gain calibration failed; invalid measurement, reference or gain readback.", cs);
      return;
    }

    bool did_voltage = false;
    bool did_current = false;

    // Voltage calibration
    if (ref_voltage <= 0.0f) {
      ESP_LOGW(TAG, "[CALIBRATION][%s] Phase %s - Skipping voltage calibration: reference voltage is 0.", cs,
               phase_labels[phase]);
    } else if (measured_voltage == 0.0f) {
      ESP_LOGW(TAG, "[CALIBRATION][%s] Phase %s - Skipping voltage calibration: measured voltage is 0.", cs,
               phase_labels[phase]);
    } else {
      uint32_t new_voltage_gain =
          static_cast<uint32_t>(std::min(65535.0f, (ref_voltage / measured_voltage) * current_voltage_gain));
      if (new_voltage_gain == 0) {
        ESP_LOGW(TAG, "[CALIBRATION][%s] Phase %s - Voltage gain would be 0. Check reference and measured voltage.", cs,
                 phase_labels[phase]);
      } else {
        if (new_voltage_gain >= 65535) {
          ESP_LOGW(TAG,
                   "[CALIBRATION][%s] Phase %s - Voltage gain exceeds 65535. You may need a higher output voltage "
                   "transformer.",
                   cs, phase_labels[phase]);
          new_voltage_gain = 65535;
        }
        gains[phase].voltage_gain = static_cast<uint16_t>(new_voltage_gain);
        did_voltage = true;
      }
    }

    // Current calibration
    if (ref_current <= 0.0f) {
      ESP_LOGW(TAG, "[CALIBRATION][%s] Phase %s - Skipping current calibration: reference current is 0.", cs,
               phase_labels[phase]);
    } else if (measured_current == 0.0f) {
      ESP_LOGW(TAG, "[CALIBRATION][%s] Phase %s - Skipping current calibration: measured current is 0.", cs,
               phase_labels[phase]);
    } else {
      uint32_t new_current_gain =
          static_cast<uint32_t>(std::min(65535.0f, (ref_current / measured_current) * current_current_gain));
      if (new_current_gain == 0) {
        ESP_LOGW(TAG, "[CALIBRATION][%s] Phase %s - Current gain would be 0. Check reference and measured current.", cs,
                 phase_labels[phase]);
      } else {
        if (new_current_gain >= 65535) {
          ESP_LOGW(TAG, "[CALIBRATION][%s] Phase %s - Current gain exceeds 65535. You may need to turn up pga gain.",
                   cs, phase_labels[phase]);
          new_current_gain = 65535;
        }
        gains[phase].current_gain = static_cast<uint16_t>(new_current_gain);
        did_current = true;
      }
    }

    // Final row output
    ESP_LOGI(TAG, "[CALIBRATION][%s] |   %c   |  %9.2f |  %9.4f | %5.2f | %6.4f |  %5u → %-5u  |  %5u → %-5u  |", cs,
             'A' + phase, measured_voltage, measured_current, ref_voltage, ref_current,
             static_cast<unsigned int>(current_voltage_gain),
             static_cast<unsigned int>(did_voltage ? gains[phase].voltage_gain : current_voltage_gain),
             static_cast<unsigned int>(current_current_gain),
             static_cast<unsigned int>(did_current ? gains[phase].current_gain : current_current_gain));
  }

  ESP_LOGI(TAG, "[CALIBRATION][%s] =====================================================================\n", cs);

  // Reuse the candidate table to retain the replaced gains for rollback.
  for (uint8_t phase = 0; phase < 3; phase++)
    std::swap(this->gain_phase_[phase], gains[phase]);
  this->write_gains_to_registers_();
  if (this->finish_gain_calibration_(gains)) {
    reservation.release();
    this->log_calibration_saved_(LOG_STR("Gain"));
  }
}

template<typename T, typename F>
bool ATM90E32Component::finish_calibration_(const LogString *name, const LogString *noun,
                                            ESPPreferenceObject &current_pref, ESPPreferenceObject &legacy_pref,
                                            const T (&values)[3], bool writes_verified, bool &has_stored, bool &unknown,
                                            bool &restored, bool (&mismatches)[3], CalibrationOperation operation,
                                            F &&rollback) {
  static_assert(sizeof(values) == CALIBRATION_PAYLOAD_SIZE, "Calibration payload size mismatch");
  const char *cs = this->get_calibration_id_();
  const bool clear = operation == CalibrationOperation::CALIBRATION_OPERATION_CLEAR;
  // A valid legacy record remains the save target until the user explicitly clears the current slot.
  const bool use_legacy = !clear && unknown && has_stored;
  auto &preference = use_legacy ? legacy_pref : current_pref;
  // Raw stored bytes, re-saved on rollback; all zero (the cleared sentinel) when nothing was stored.
  uint8_t previous_stored[CALIBRATION_PAYLOAD_SIZE]{};
  bool attempt = writes_verified && operation != CalibrationOperation::CALIBRATION_OPERATION_ABORT;
  const bool have_backup =
      (!unknown && !has_stored) || (attempt && (!unknown || use_legacy || clear) && preference.load(&previous_stored));
  if (attempt && !have_backup && !clear) {
    attempt = false;
    ESP_LOGE(TAG,
             "[CALIBRATION][%s] Failed to load stored %s calibration "
             "values; refusing to overwrite them. "
             "Clear stored %s calibrations and retry.",
             cs, LOG_STR_ARG(noun), LOG_STR_ARG(noun));
  }

  bool persisted = false;
  if (attempt) {
    const uint8_t cleared[CALIBRATION_PAYLOAD_SIZE]{};
    const bool saved = clear ? preference.save(&cleared) : preference.save(&values);
    persisted = saved && preference.sync();
    if (clear && saved && !persisted && !have_backup) {
      // The backend can still flush this clear. Keep the verified config values and reservation until it does.
      this->status_set_warning();
      ESP_LOGW(TAG, "[CALIBRATION][%s] %s clear pending while storage is unavailable.", cs, LOG_STR_ARG(name));
      this->set_interval(CLEAR_SYNC_INTERVAL_ID, 1000, [this, &current_pref]() {
        const uint8_t cleared[CALIBRATION_PAYLOAD_SIZE]{};
        if (current_pref.save(&cleared) && current_pref.sync()) {
          this->cancel_interval(CLEAR_SYNC_INTERVAL_ID);
          this->complete_clear_(current_pref);
        }
      });
      return true;
    }
  }

  if (persisted) {
    if (clear) {
      this->complete_clear_(current_pref);
    } else {
      set_calibration_saved(true, has_stored, restored, mismatches);
    }
    return true;
  }

  this->status_set_warning();
  if (clear) {
    ESP_LOGE(TAG, "[CALIBRATION][%s] Failed to clear %s calibrations!", cs, LOG_STR_ARG(noun));
  } else if (attempt) {
    ESP_LOGE(TAG, "[CALIBRATION][%s] Failed to save %s calibration to memory!", cs, LOG_STR_ARG(noun));
  }

  const bool rollback_verified = rollback();

  if (attempt && have_backup) {
    if (!preference.save(&previous_stored) || !preference.sync()) {
      ESP_LOGE(TAG, "[CALIBRATION][%s] Failed to persist restored %s calibration values!", cs, LOG_STR_ARG(noun));
    }
  }

  if (!rollback_verified) {
    ESP_LOGE(TAG, "[CALIBRATION][%s] %s calibration failed; rollback readback verification failed.", cs,
             LOG_STR_ARG(name));
    return false;
  }
  ESP_LOGE(TAG, "[CALIBRATION][%s] %s calibration failed; previous values restored.", cs, LOG_STR_ARG(name));
  return false;
}

bool ATM90E32Component::finish_gain_calibration_(const GainCalibration (&previous)[3], CalibrationOperation operation) {
  return this->finish_calibration_(
      LOG_STR("Gain"), LOG_STR("gain"), this->gain_calibration_pref_, this->legacy_gain_pref_, this->gain_phase_,
      this->verify_gain_writes_(), this->has_stored_gain_calibration_, this->gain_preference_unknown_,
      this->restored_gain_calibration_, this->gain_calibration_mismatch_, operation, [this, &previous]() {
        for (uint8_t phase = 0; phase < 3; phase++)
          this->gain_phase_[phase] = previous[phase];
        this->write_gains_to_registers_();
        if (this->verify_gain_writes_())
          return true;
        this->restored_gain_calibration_ = false;
        for (bool &mismatch : this->gain_calibration_mismatch_)
          mismatch = false;
        return false;
      });
}

bool ATM90E32Component::finish_offset_calibration_(const OffsetCalibration (&previous)[3], OffsetCalibrationType type,
                                                   CalibrationOperation operation) {
  const bool power_offsets = type == OffsetCalibrationType::OFFSET_CALIBRATION_TYPE_POWER;
  return this->finish_calibration_(
      offset_calibration_name(power_offsets), offset_calibration_name(power_offsets),
      power_offsets ? this->power_offset_pref_ : this->offset_pref_,
      power_offsets ? this->legacy_power_offset_pref_ : this->legacy_offset_pref_,
      power_offsets ? this->power_offset_phase_ : this->offset_phase_,
      operation != CalibrationOperation::CALIBRATION_OPERATION_ABORT && this->verify_offset_writes_(type),
      power_offsets ? this->has_stored_power_offset_calibration_ : this->has_stored_offset_calibration_,
      power_offsets ? this->power_offset_preference_unknown_ : this->offset_preference_unknown_,
      power_offsets ? this->restored_power_offset_calibration_ : this->restored_offset_calibration_,
      power_offsets ? this->power_offset_calibration_mismatch_ : this->offset_calibration_mismatch_, operation,
      [this, &previous, type]() {
        this->calibration_busy_ = true;
        this->set_publish_interval_flag_(false);
        if (this->write_and_verify_offsets_(previous, type)) {
          this->settle_offsets_();
          return true;
        }
        // The previous restore and mismatch flags stay hidden until rollback verifies and settles.
        this->set_interval(ROLLBACK_INTERVAL_ID, 1000, [this, type]() {
          // The failed rollback already copied the intended values into the runtime table.
          const auto &offsets = type == OffsetCalibrationType::OFFSET_CALIBRATION_TYPE_POWER ? this->power_offset_phase_
                                                                                             : this->offset_phase_;
          if (this->write_and_verify_offsets_(offsets, type)) {
            this->cancel_interval(ROLLBACK_INTERVAL_ID);
            this->settle_offsets_();
          }
        });
        return false;
      });
}

bool ATM90E32Component::write_and_verify_offsets_(const OffsetCalibration (&offsets)[3], OffsetCalibrationType type) {
  for (uint8_t phase = 0; phase < 3; phase++)
    this->write_offsets_to_registers_(phase, offsets[phase].first_offset, offsets[phase].second_offset, type);
  return this->verify_offset_writes_(type);
}

void ATM90E32Component::settle_offsets_(const LogString *completion) {
  this->set_timeout(1000, [this, completion]() {
    this->calibration_busy_ = false;
    if (completion != nullptr) {
      ESP_LOGI(TAG, "[CALIBRATION][%s] %s", this->get_calibration_id_(), LOG_STR_ARG(completion));
    }
  });
}

void ATM90E32Component::run_offset_calibrations() {
  this->start_offset_calibration_(OffsetCalibrationType::OFFSET_CALIBRATION_TYPE_VOLTAGE_CURRENT);
}

void ATM90E32Component::run_power_offset_calibrations() {
  this->start_offset_calibration_(OffsetCalibrationType::OFFSET_CALIBRATION_TYPE_POWER);
}

void ATM90E32Component::start_offset_calibration_(OffsetCalibrationType type) {
  if (!this->begin_calibration_action_())
    return;
  if (!this->enable_offset_calibration_) {
    const ResetFlagOnExit reservation{this->calibration_busy_};
    ESP_LOGW(TAG,
             "[CALIBRATION][%s] Offset calibration is disabled! Enable it first with enable_offset_calibration: true",
             this->get_calibration_id_());
    return;
  }

  const bool power_offsets = type == OffsetCalibrationType::OFFSET_CALIBRATION_TYPE_POWER;
  if (!this->calibration_storage_known_(
          power_offsets ? this->power_offset_preference_unknown_ && !this->has_stored_power_offset_calibration_
                        : this->offset_preference_unknown_ && !this->has_stored_offset_calibration_,
          offset_calibration_name(power_offsets))) {
    this->calibration_busy_ = false;
    return;
  }
  const auto *offsets = power_offsets ? this->power_offset_phase_ : this->offset_phase_;
  for (uint8_t phase = 0; phase < 3; phase++)
    this->previous_offsets_[phase] = offsets[phase];
  // A sensor or logging callback can request calibration during a measurement/publication pass.
  this->defer([this, type]() {
    for (uint8_t phase = 0; phase < 3; phase++)
      this->write_offsets_to_registers_(phase, 0, 0, type);
    if (!this->verify_offset_writes_(type)) {
      this->complete_offset_calibration_(type, CalibrationOperation::CALIBRATION_OPERATION_ABORT);
      return;
    }
    // Allow fresh 16-cycle measurements after removing the previous correction.
    this->set_timeout(1000, [this, type]() { this->sample_offset_calibration_(type); });
  });
}

void ATM90E32Component::sample_offset_calibration_(OffsetCalibrationType type) {
  const char *cs = this->get_calibration_id_();
  const bool power_offsets = type == OffsetCalibrationType::OFFSET_CALIBRATION_TYPE_POWER;
  ESP_LOGI(TAG, "[CALIBRATION][%s] ", cs);
  ESP_LOGI(TAG, "[CALIBRATION][%s] ===================== %s Calibration =====================", cs,
           LOG_STR_ARG(power_offsets ? LOG_STR("Power Offset") : LOG_STR("Offset")));
  ESP_LOGI(TAG, "[CALIBRATION][%s] ---------------------------------------------------------------------", cs);
  if (power_offsets) {
    ESP_LOGI(TAG, "[CALIBRATION][%s] | Phase | offset_active_power | offset_reactive_power |", cs);
  } else {
    ESP_LOGI(TAG, "[CALIBRATION][%s] | Phase | offset_voltage | offset_current |", cs);
  }
  ESP_LOGI(TAG, "[CALIBRATION][%s] ---------------------------------------------------------------------", cs);

  OffsetCalibration offsets[3];
  for (uint8_t phase = 0; phase < 3; phase++) {
    const bool valid = power_offsets ? this->calibrate_power_offset(phase, false, offsets[phase].first_offset) &&
                                           this->calibrate_power_offset(phase, true, offsets[phase].second_offset)
                                     : this->calibrate_offset(phase, true, offsets[phase].first_offset) &&
                                           this->calibrate_offset(phase, false, offsets[phase].second_offset);
    if (!valid) {
      this->complete_offset_calibration_(type, CalibrationOperation::CALIBRATION_OPERATION_ABORT);
      return;
    }
  }
  for (uint8_t phase = 0; phase < 3; phase++) {
    this->write_offsets_to_registers_(phase, offsets[phase].first_offset, offsets[phase].second_offset, type);
    ESP_LOGI(TAG, "[CALIBRATION][%s] |   %c   |       %6d        |        %6d        |", cs, 'A' + phase,
             offsets[phase].first_offset, offsets[phase].second_offset);
  }
  ESP_LOGI(TAG, "[CALIBRATION][%s] =====================================================================\n", cs);

  // Keep uncorrected samples out of polling and subsequent gain calibration.
  this->set_timeout(1000, [this, type]() {
    this->complete_offset_calibration_(type, CalibrationOperation::CALIBRATION_OPERATION_SAVE);
  });
}

void ATM90E32Component::complete_offset_calibration_(OffsetCalibrationType type, CalibrationOperation operation) {
  if (this->finish_offset_calibration_(this->previous_offsets_, type, operation)) {
    this->calibration_busy_ = false;
    this->log_calibration_saved_(offset_calibration_name(type == OffsetCalibrationType::OFFSET_CALIBRATION_TYPE_POWER));
  }
}

void ATM90E32Component::log_calibration_saved_(const LogString *name) {
  ESP_LOGI(TAG, "[CALIBRATION][%s] %s calibration saved to memory. %s calibration completed and verified.",
           this->get_calibration_id_(), LOG_STR_ARG(name), LOG_STR_ARG(name));
}

void ATM90E32Component::complete_clear_(ESPPreferenceObject &preference) {
  if (&preference == &this->gain_calibration_pref_) {
    this->gain_preference_unknown_ = false;
    set_calibration_saved(false, this->has_stored_gain_calibration_, this->restored_gain_calibration_,
                          this->gain_calibration_mismatch_);
    this->calibration_busy_ = false;
    ESP_LOGI(TAG, "[CALIBRATION][%s] Gain calibrations cleared; config values verified.", this->get_calibration_id_());
    return;
  }
  const bool power = &preference == &this->power_offset_pref_;
  (power ? this->power_offset_preference_unknown_ : this->offset_preference_unknown_) = false;
  set_calibration_saved(false,
                        power ? this->has_stored_power_offset_calibration_ : this->has_stored_offset_calibration_,
                        power ? this->restored_power_offset_calibration_ : this->restored_offset_calibration_,
                        power ? this->power_offset_calibration_mismatch_ : this->offset_calibration_mismatch_);
  this->settle_offsets_(power ? LOG_STR("Power offsets cleared.") : LOG_STR("Offsets cleared."));
}

void ATM90E32Component::write_gains_to_registers_() {
  this->write16_(ATM90E32_REGISTER_CFGREGACCEN, 0x55AA);

  for (int phase = 0; phase < 3; phase++) {
    this->write16_(voltage_gain_registers[phase], this->gain_phase_[phase].voltage_gain);
    this->write16_(current_gain_registers[phase], this->gain_phase_[phase].current_gain);
  }

  this->write_thresholds_();
  this->write16_(ATM90E32_REGISTER_CFGREGACCEN, 0x0000);
}

void ATM90E32Component::write_thresholds_() {
  static constexpr uint16_t LEGACY_OITH = 0xC000;
  struct GainRange {
    uint16_t min{UINT16_MAX};
    uint16_t max{0};
  };
  // Reads back the gain registers of the configured phases; {0, 0} when none are configured.
  auto read_gain_range = [this](const bool (&configured)[3], const uint16_t (&registers)[3]) {
    GainRange range;
    for (uint8_t phase = 0; phase < 3; phase++) {
      if (configured[phase]) {
        const uint16_t gain = this->read16_(registers[phase]);
        range.min = std::min(range.min, gain);
        range.max = std::max(range.max, gain);
      }
    }
    if (range.max == 0)
      range.min = 0;
    return range;
  };
  const GainRange voltage = read_gain_range(this->has_config_voltage_gain_, this->voltage_gain_registers);
  const GainRange current = read_gain_range(this->has_config_current_gain_, this->current_gain_registers);
  const bool current_configured = !std::isnan(this->threshold_current_peak_a_);
#ifdef USE_TEXT_SENSOR
  this->use_voltage_threshold_flags_ = voltage.min == voltage.max;
  if (!this->use_voltage_threshold_flags_) {
    ESP_LOGW(TAG, "Phase voltage gains differ; using per-phase RMS voltage alarms");
  }
  // The shared OITH is encoded at the highest gain, so a lower-gain phase would flag below current_peak.
  this->use_current_threshold_flags_ = current.min == current.max;
  if (!this->use_current_threshold_flags_ && current_configured) {
    ESP_LOGW(TAG, "Phase current gains differ; using per-phase RMS over-current alarms");
  }
#endif

  const uint16_t sagth = calculate_voltage_threshold_from_volts(this->threshold_voltage_sag_v_, voltage.min);
  const uint16_t ovth = calculate_voltage_threshold_from_volts(this->threshold_voltage_peak_v_, voltage.max);
  const uint16_t oith = current_configured
                            ? calculate_current_threshold_from_amps(this->threshold_current_peak_a_, current.max)
                            : LEGACY_OITH;
  ESP_LOGD(TAG, "Thresholds: SAGTH=0x%04" PRIX16 ", OVTH=0x%04" PRIX16 ", OITH=0x%04" PRIX16, sagth, ovth, oith);
  this->write16_(ATM90E32_REGISTER_SAGTH, sagth);
  this->write16_(ATM90E32_REGISTER_OVTH, ovth);
  this->write16_(ATM90E32_REGISTER_OITH, oith);
}

void ATM90E32Component::write_offsets_to_registers_(uint8_t phase, int16_t first_offset, int16_t second_offset,
                                                    OffsetCalibrationType type) {
  const bool power_offsets = type == OffsetCalibrationType::OFFSET_CALIBRATION_TYPE_POWER;
  OffsetCalibration &offsets = power_offsets ? this->power_offset_phase_[phase] : this->offset_phase_[phase];
  offsets.first_offset = first_offset;
  offsets.second_offset = second_offset;
  const uint16_t *first_registers = power_offsets ? this->power_offset_registers : this->voltage_offset_registers;
  const uint16_t *second_registers =
      power_offsets ? this->reactive_power_offset_registers : this->current_offset_registers;
  this->write16_(ATM90E32_REGISTER_CFGREGACCEN, 0x55AA);
  this->write16_(first_registers[phase], static_cast<uint16_t>(first_offset));
  this->write16_(second_registers[phase], static_cast<uint16_t>(second_offset));
  this->write16_(ATM90E32_REGISTER_CFGREGACCEN, 0x0000);
}

void ATM90E32Component::restore_gain_calibrations_(ESPPreferenceObject legacy_pref) {
  this->legacy_gain_pref_ = legacy_pref;
  const char *cs = this->get_calibration_id_();
  for (uint8_t i = 0; i < 3; ++i) {
    this->config_gain_phase_[i].voltage_gain = this->phase_[i].voltage_gain_;
    this->config_gain_phase_[i].current_gain = this->phase_[i].ct_gain_;
    this->gain_phase_[i] = this->config_gain_phase_[i];
  }

  const bool have_current = this->gain_calibration_pref_.load(&this->gain_phase_);
  this->gain_preference_unknown_ = !have_current;
  // A legacy table can still be used at runtime without overwriting an unreadable current slot.
  const bool have_data = have_current || legacy_pref.load(&this->gain_phase_);
  bool all_zero = true;
  bool same_as_config = true;
  if (have_data) {
    for (uint8_t phase = 0; phase < 3; ++phase) {
      const auto &config = this->config_gain_phase_[phase];
      const auto &saved = this->gain_phase_[phase];
      if (saved.voltage_gain != 0 || saved.current_gain != 0)
        all_zero = false;
      if (saved.voltage_gain != config.voltage_gain || saved.current_gain != config.current_gain)
        same_as_config = false;
    }
  }

  // A stored table equal to the config still counts as stored, so it is backed up and can be cleared;
  // it is only not reported as restored from flash.
  this->has_stored_gain_calibration_ = have_data && !all_zero;
  if (!this->has_stored_gain_calibration_) {
    for (uint8_t phase = 0; phase < 3; ++phase)
      this->gain_phase_[phase] = this->config_gain_phase_[phase];
    ESP_LOGW(TAG, "[CALIBRATION][%s] No stored gain calibrations found. Using config file values.", cs);
  }

  this->write_gains_to_registers_();
  const bool initial_values_verified = this->verify_gain_writes_();
  if (initial_values_verified) {
    for (uint8_t phase = 0; phase < 3; ++phase) {
      this->gain_calibration_mismatch_[phase] =
          this->has_stored_gain_calibration_ &&
          ((this->has_config_voltage_gain_[phase] &&
            this->gain_phase_[phase].voltage_gain != this->config_gain_phase_[phase].voltage_gain) ||
           (this->has_config_current_gain_[phase] &&
            this->gain_phase_[phase].current_gain != this->config_gain_phase_[phase].current_gain));
    }
    this->restored_gain_calibration_ = this->has_stored_gain_calibration_ && !same_as_config;
    return;
  }

  for (uint8_t phase = 0; phase < 3; ++phase) {
    this->gain_calibration_mismatch_[phase] = false;
    this->gain_phase_[phase] = this->config_gain_phase_[phase];
  }
  this->write_gains_to_registers_();
  const bool fallback_verified = this->verify_gain_writes_();
  this->restored_gain_calibration_ = false;
  if (fallback_verified) {
    ESP_LOGE(TAG, "[CALIBRATION][%s] %s calibration restore failed verification; config values verified.", cs,
             LOG_STR_LITERAL("gain"));
  } else {
    ESP_LOGE(TAG, "[CALIBRATION][%s] %s calibration restore and config fallback both failed verification.", cs,
             LOG_STR_LITERAL("gain"));
  }
}

void ATM90E32Component::restore_offset_calibrations_(OffsetCalibrationType type, ESPPreferenceObject legacy_pref) {
  const bool power_offsets = type == OffsetCalibrationType::OFFSET_CALIBRATION_TYPE_POWER;
  (power_offsets ? this->legacy_power_offset_pref_ : this->legacy_offset_pref_) = legacy_pref;
  const char *cs = this->get_calibration_id_();
  const LogString *name = power_offsets ? LOG_STR("power offset") : LOG_STR("offset");
  OffsetCalibration(*offsets)[3] = power_offsets ? &this->power_offset_phase_ : &this->offset_phase_;
  OffsetCalibration(*config_offsets)[3] =
      power_offsets ? &this->config_power_offset_phase_ : &this->config_offset_phase_;
  ESPPreferenceObject *preference = power_offsets ? &this->power_offset_pref_ : &this->offset_pref_;
  bool *has_stored =
      power_offsets ? &this->has_stored_power_offset_calibration_ : &this->has_stored_offset_calibration_;
  bool *restored = power_offsets ? &this->restored_power_offset_calibration_ : &this->restored_offset_calibration_;
  bool *mismatches = power_offsets ? this->power_offset_calibration_mismatch_ : this->offset_calibration_mismatch_;
  const bool *has_first = power_offsets ? this->has_config_active_power_offset_ : this->has_config_voltage_offset_;
  const bool *has_second = power_offsets ? this->has_config_reactive_power_offset_ : this->has_config_current_offset_;

  for (uint8_t i = 0; i < 3; ++i)
    (*config_offsets)[i] = (*offsets)[i];

  const bool have_current = preference->load(offsets);
  (power_offsets ? this->power_offset_preference_unknown_ : this->offset_preference_unknown_) = !have_current;
  const bool have_data = have_current || legacy_pref.load(offsets);
  bool all_zero = true;
  if (have_data) {
    for (const auto &phase : *offsets) {
      if (phase.first_offset != 0 || phase.second_offset != 0) {
        all_zero = false;
        break;
      }
    }
  }

  *has_stored = have_data && !all_zero;

  if (!*has_stored) {
    for (uint8_t phase = 0; phase < 3; phase++)
      (*offsets)[phase] = (*config_offsets)[phase];
    ESP_LOGW(TAG, "[CALIBRATION][%s] No stored %s calibrations found. Using default values.", cs, LOG_STR_ARG(name));
  }

  for (uint8_t phase = 0; phase < 3; phase++) {
    this->write_offsets_to_registers_(phase, (*offsets)[phase].first_offset, (*offsets)[phase].second_offset, type);
  }
  const bool initial_values_verified = this->verify_offset_writes_(type);
  if (initial_values_verified) {
    for (uint8_t phase = 0; phase < 3; phase++) {
      mismatches[phase] =
          *has_stored &&
          ((has_first[phase] && (*offsets)[phase].first_offset != (*config_offsets)[phase].first_offset) ||
           (has_second[phase] && (*offsets)[phase].second_offset != (*config_offsets)[phase].second_offset));
    }
    *restored = *has_stored;
    ESP_LOGI(TAG, "[CALIBRATION][%s] %s calibration values verified.", cs, LOG_STR_ARG(name));
    return;
  }

  for (uint8_t phase = 0; phase < 3; phase++)
    mismatches[phase] = false;
  for (uint8_t phase = 0; phase < 3; phase++) {
    (*offsets)[phase] = (*config_offsets)[phase];
    this->write_offsets_to_registers_(phase, (*offsets)[phase].first_offset, (*offsets)[phase].second_offset, type);
  }
  const bool fallback_verified = this->verify_offset_writes_(type);
  *restored = false;
  if (fallback_verified) {
    ESP_LOGE(TAG, "[CALIBRATION][%s] %s calibration restore failed verification; config values verified.", cs,
             LOG_STR_ARG(name));
  } else {
    ESP_LOGE(TAG, "[CALIBRATION][%s] %s calibration restore and config fallback both failed verification.", cs,
             LOG_STR_ARG(name));
  }
}

void ATM90E32Component::clear_gain_calibrations() {
  if (!this->begin_calibration_action_())
    return;
  const char *cs = this->get_calibration_id_();
  if (!this->has_stored_gain_calibration_ && !this->gain_preference_unknown_) {
    ESP_LOGI(TAG, "[CALIBRATION][%s] No stored gain calibrations to clear. Current values:", cs);
    ESP_LOGI(TAG, "[CALIBRATION][%s] ----------------------------------------------------------", cs);
    ESP_LOGI(TAG, "[CALIBRATION][%s] | Phase | voltage_gain | current_gain |", cs);
    ESP_LOGI(TAG, "[CALIBRATION][%s] ----------------------------------------------------------", cs);
    for (int phase = 0; phase < 3; phase++) {
      ESP_LOGI(TAG, "[CALIBRATION][%s] |   %c   |    %6u    |    %6u    |", cs, 'A' + phase,
               this->gain_phase_[phase].voltage_gain, this->gain_phase_[phase].current_gain);
    }
    ESP_LOGI(TAG, "[CALIBRATION][%s] ==========================================================\n", cs);
    this->calibration_busy_ = false;
    return;
  }

  ESP_LOGI(TAG, "[CALIBRATION][%s] Clearing stored gain calibrations and restoring config-defined values", cs);
  GainCalibration previous[3] = {this->gain_phase_[0], this->gain_phase_[1], this->gain_phase_[2]};
  ESP_LOGI(TAG, "[CALIBRATION][%s] ----------------------------------------------------------", cs);
  ESP_LOGI(TAG, "[CALIBRATION][%s] | Phase | voltage_gain | current_gain |", cs);
  ESP_LOGI(TAG, "[CALIBRATION][%s] ----------------------------------------------------------", cs);

  for (int phase = 0; phase < 3; phase++) {
    uint16_t voltage_gain = this->phase_[phase].voltage_gain_;
    uint16_t current_gain = this->phase_[phase].ct_gain_;

    this->config_gain_phase_[phase].voltage_gain = voltage_gain;
    this->config_gain_phase_[phase].current_gain = current_gain;
    this->gain_phase_[phase].voltage_gain = voltage_gain;
    this->gain_phase_[phase].current_gain = current_gain;

    ESP_LOGI(TAG, "[CALIBRATION][%s] |   %c   |    %6u    |    %6u    |", cs, 'A' + phase, voltage_gain, current_gain);
  }
  ESP_LOGI(TAG, "[CALIBRATION][%s] ==========================================================\n", cs);

  this->write_gains_to_registers_();  // Apply them to the chip immediately
  if (!this->finish_gain_calibration_(previous, CalibrationOperation::CALIBRATION_OPERATION_CLEAR))
    this->calibration_busy_ = false;
}

void ATM90E32Component::clear_offset_calibrations() {
  if (this->begin_calibration_action_())
    this->defer([this]() { this->clear_offset_calibrations_(); });
}

void ATM90E32Component::clear_offset_calibrations_() {
  const char *cs = this->get_calibration_id_();
  if (!this->has_stored_offset_calibration_ && !this->offset_preference_unknown_) {
    const ResetFlagOnExit reservation{this->calibration_busy_};
    ESP_LOGI(TAG, "[CALIBRATION][%s] No stored offset calibrations to clear. Current values:", cs);
    ESP_LOGI(TAG, "[CALIBRATION][%s] --------------------------------------------------------------", cs);
    ESP_LOGI(TAG, "[CALIBRATION][%s] | Phase | offset_voltage | offset_current |", cs);
    ESP_LOGI(TAG, "[CALIBRATION][%s] --------------------------------------------------------------", cs);
    for (uint8_t phase = 0; phase < 3; phase++) {
      ESP_LOGI(TAG, "[CALIBRATION][%s] |   %c   |     %6d      |     %6d      |", cs, 'A' + phase,
               this->offset_phase_[phase].first_offset, this->offset_phase_[phase].second_offset);
    }
    ESP_LOGI(TAG, "[CALIBRATION][%s] ==============================================================\n", cs);
    return;
  }

  ESP_LOGI(TAG, "[CALIBRATION][%s] Clearing stored offset calibrations and restoring config-defined values", cs);
  OffsetCalibration previous[3] = {this->offset_phase_[0], this->offset_phase_[1], this->offset_phase_[2]};
  ESP_LOGI(TAG, "[CALIBRATION][%s] --------------------------------------------------------------", cs);
  ESP_LOGI(TAG, "[CALIBRATION][%s] | Phase | offset_voltage | offset_current |", cs);
  ESP_LOGI(TAG, "[CALIBRATION][%s] --------------------------------------------------------------", cs);

  for (uint8_t phase = 0; phase < 3; phase++) {
    int16_t voltage_offset =
        this->has_config_voltage_offset_[phase] ? this->config_offset_phase_[phase].first_offset : 0;
    int16_t current_offset =
        this->has_config_current_offset_[phase] ? this->config_offset_phase_[phase].second_offset : 0;
    this->write_offsets_to_registers_(phase, voltage_offset, current_offset,
                                      OffsetCalibrationType::OFFSET_CALIBRATION_TYPE_VOLTAGE_CURRENT);
    ESP_LOGI(TAG, "[CALIBRATION][%s] |   %c   |     %6d      |     %6d      |", cs, 'A' + phase, voltage_offset,
             current_offset);
  }
  ESP_LOGI(TAG, "[CALIBRATION][%s] ==============================================================\n", cs);

  this->finish_offset_calibration_(previous, OffsetCalibrationType::OFFSET_CALIBRATION_TYPE_VOLTAGE_CURRENT,
                                   CalibrationOperation::CALIBRATION_OPERATION_CLEAR);
}

void ATM90E32Component::clear_power_offset_calibrations() {
  if (this->begin_calibration_action_())
    this->defer([this]() { this->clear_power_offset_calibrations_(); });
}

void ATM90E32Component::clear_power_offset_calibrations_() {
  const char *cs = this->get_calibration_id_();
  if (!this->has_stored_power_offset_calibration_ && !this->power_offset_preference_unknown_) {
    const ResetFlagOnExit reservation{this->calibration_busy_};
    ESP_LOGI(TAG, "[CALIBRATION][%s] No stored power offsets to clear. Current values:", cs);
    ESP_LOGI(TAG, "[CALIBRATION][%s] ---------------------------------------------------------------------", cs);
    ESP_LOGI(TAG, "[CALIBRATION][%s] | Phase | offset_active_power | offset_reactive_power |", cs);
    ESP_LOGI(TAG, "[CALIBRATION][%s] ---------------------------------------------------------------------", cs);
    for (uint8_t phase = 0; phase < 3; phase++) {
      ESP_LOGI(TAG, "[CALIBRATION][%s] |   %c   |       %6d        |        %6d        |", cs, 'A' + phase,
               this->power_offset_phase_[phase].first_offset, this->power_offset_phase_[phase].second_offset);
    }
    ESP_LOGI(TAG, "[CALIBRATION][%s] =====================================================================\n", cs);
    return;
  }

  ESP_LOGI(TAG, "[CALIBRATION][%s] Clearing stored power offsets and restoring config-defined values", cs);
  OffsetCalibration previous[3] = {this->power_offset_phase_[0], this->power_offset_phase_[1],
                                   this->power_offset_phase_[2]};
  ESP_LOGI(TAG, "[CALIBRATION][%s] ---------------------------------------------------------------------", cs);
  ESP_LOGI(TAG, "[CALIBRATION][%s] | Phase | offset_active_power | offset_reactive_power |", cs);
  ESP_LOGI(TAG, "[CALIBRATION][%s] ---------------------------------------------------------------------", cs);

  for (uint8_t phase = 0; phase < 3; phase++) {
    int16_t active_offset =
        this->has_config_active_power_offset_[phase] ? this->config_power_offset_phase_[phase].first_offset : 0;
    int16_t reactive_offset =
        this->has_config_reactive_power_offset_[phase] ? this->config_power_offset_phase_[phase].second_offset : 0;
    this->write_offsets_to_registers_(phase, active_offset, reactive_offset,
                                      OffsetCalibrationType::OFFSET_CALIBRATION_TYPE_POWER);
    ESP_LOGI(TAG, "[CALIBRATION][%s] |   %c   |       %6d        |        %6d        |", cs, 'A' + phase, active_offset,
             reactive_offset);
  }
  ESP_LOGI(TAG, "[CALIBRATION][%s] =====================================================================\n", cs);

  this->finish_offset_calibration_(previous, OffsetCalibrationType::OFFSET_CALIBRATION_TYPE_POWER,
                                   CalibrationOperation::CALIBRATION_OPERATION_CLEAR);
}

bool ATM90E32Component::calibrate_offset(uint8_t phase, bool voltage, int16_t &offset) {
  const uint8_t num_reads = 5;
  uint64_t total_value = 0;

  for (uint8_t i = 0; i < num_reads; ++i) {
    int32_t reading;
    if (!this->read32_((voltage ? ATM90E32_REGISTER_URMS : ATM90E32_REGISTER_IRMS) + phase,
                       (voltage ? ATM90E32_REGISTER_URMSLSB : ATM90E32_REGISTER_IRMSLSB) + phase, reading))
      return false;
    total_value += static_cast<uint32_t>(reading);
  }

  const uint32_t average_value = total_value / num_reads;
  const uint32_t shifted = average_value >> 7;
  offset = static_cast<int16_t>(~shifted + 1);  // Takes lower 16 bits
  return true;
}

bool ATM90E32Component::calibrate_power_offset(uint8_t phase, bool reactive, int16_t &offset) {
  const uint8_t num_reads = 5;
  int64_t total_value = 0;

  for (uint8_t i = 0; i < num_reads; ++i) {
    int32_t reading;
    if (!this->read32_((reactive ? ATM90E32_REGISTER_QMEAN : ATM90E32_REGISTER_PMEAN) + phase,
                       (reactive ? ATM90E32_REGISTER_QMEANLSB : ATM90E32_REGISTER_PMEANLSB) + phase, reading))
      return false;
    total_value += reading;
  }

  offset = static_cast<int16_t>(-(total_value / num_reads));  // Takes the lower 16 bits
  return true;
}

bool ATM90E32Component::verify_gain_writes_() {
  const char *cs = this->get_calibration_id_();
  bool success = true;
  for (uint8_t phase = 0; phase < 3; phase++) {
    const int32_t read_voltage = this->read16_checked_(voltage_gain_registers[phase]);
    const int32_t read_current = this->read16_checked_(current_gain_registers[phase]);

    if (read_voltage != this->gain_phase_[phase].voltage_gain ||
        read_current != this->gain_phase_[phase].current_gain) {
      ESP_LOGE(TAG, "[CALIBRATION][%s] Mismatch detected for Phase %s!", cs, phase_labels[phase]);
      success = false;
    }
  }
  return success;  // Return true if all writes were successful, false otherwise
}

bool ATM90E32Component::verify_offset_writes_(OffsetCalibrationType type) {
  const bool power_offsets = type == OffsetCalibrationType::OFFSET_CALIBRATION_TYPE_POWER;
  const char *cs = this->get_calibration_id_();
  const LogString *name = offset_calibration_name(power_offsets);
  const LogString *first_name = power_offsets ? LOG_STR("active") : LOG_STR("voltage");
  const LogString *second_name = power_offsets ? LOG_STR("reactive") : LOG_STR("current");
  const OffsetCalibration *offsets = power_offsets ? this->power_offset_phase_ : this->offset_phase_;
  const uint16_t *first_registers = power_offsets ? this->power_offset_registers : this->voltage_offset_registers;
  const uint16_t *second_registers =
      power_offsets ? this->reactive_power_offset_registers : this->current_offset_registers;
  bool success = true;
  for (uint8_t phase = 0; phase < 3; phase++) {
    const int32_t first = this->read16_checked_(first_registers[phase]);
    const int32_t second = this->read16_checked_(second_registers[phase]);
    if (first < 0 || second < 0 || !offset_register_value_matches(first, offsets[phase].first_offset) ||
        !offset_register_value_matches(second, offsets[phase].second_offset)) {
      ESP_LOGE(TAG, "[CALIBRATION][%s] %s readback failed for Phase %s: %s %d/%d, %s %d/%d.", cs, LOG_STR_ARG(name),
               phase_labels[phase], LOG_STR_ARG(first_name), static_cast<int16_t>(first), offsets[phase].first_offset,
               LOG_STR_ARG(second_name), static_cast<int16_t>(second), offsets[phase].second_offset);
      success = false;
    }
  }
  return success;
}

#ifdef USE_TEXT_SENSOR
void ATM90E32Component::check_phase_status() { this->check_status_(true, false); }

void ATM90E32Component::check_freq_status() { this->check_status_(false, true); }

void ATM90E32Component::check_status_(bool check_phase, bool check_frequency) {
  if (this->calibration_busy_)
    return;
  const bool has_phase_status =
      check_phase &&
      std::ranges::any_of(this->phase_status_text_sensor_, [](const auto *sensor) { return sensor != nullptr; });
  const bool has_frequency_status = check_frequency && this->frequency_status_text_sensor_ != nullptr;
  if (!has_phase_status && !has_frequency_status)
    return;

  const int32_t state0 = has_phase_status ? this->read16_checked_(ATM90E32_REGISTER_EMMSTATE0) : 0;
  if (state0 < 0 && !has_frequency_status)
    return;
  const int32_t state1 = this->read16_checked_(ATM90E32_REGISTER_EMMSTATE1);
  if (state1 < 0)
    return;
  if (!this->calibration_busy_ && has_phase_status && state0 >= 0)
    this->publish_phase_status_(static_cast<uint16_t>(state0), static_cast<uint16_t>(state1));
  if (!this->calibration_busy_ && has_frequency_status)
    this->publish_freq_status_(static_cast<uint16_t>(state1));
}

void ATM90E32Component::publish_phase_status_(uint16_t state0, uint16_t state1) {
  static constexpr uint16_t OVER_CURRENT_FLAGS[3] = {ATM90E32_STATUS_S0_OIPHASEAST, ATM90E32_STATUS_S0_OIPHASEBST,
                                                     ATM90E32_STATUS_S0_OIPHASECST};
  static constexpr float LEGACY_OVER_CURRENT_A = 65.53f;
  const bool current_configured = !std::isnan(this->threshold_current_peak_a_);
  const float current_limit = current_configured ? this->threshold_current_peak_a_ : LEGACY_OVER_CURRENT_A;

  for (int phase = 0; phase < 3 && !this->calibration_busy_; phase++) {
    auto *sensor = this->phase_status_text_sensor_[phase];
    if (sensor == nullptr)
      continue;

    char status[sizeof("Over Current; Over Voltage; Voltage Sag; Phase Loss; ")];
    size_t length = 0;
    bool over_voltage = state0 & this->over_voltage_flags[phase];
    bool voltage_sag = state1 & this->voltage_sag_flags[phase];
    if (!this->use_voltage_threshold_flags_) {
      const float voltage = this->get_phase_voltage_(phase);
      if (std::isnan(voltage))
        continue;
      over_voltage = voltage > this->threshold_voltage_peak_v_;
      voltage_sag = voltage < this->threshold_voltage_sag_v_;
    }

    const float current = this->has_config_current_gain_[phase] ? this->get_phase_current_(phase) : 0.0f;
    if (std::isnan(current))
      continue;
    if ((current_configured && this->use_current_threshold_flags_ && (state0 & OVER_CURRENT_FLAGS[phase])) ||
        current > current_limit)
      length = buf_append_str(status, sizeof(status), length, "Over Current; ");
    if (over_voltage)
      length = buf_append_str(status, sizeof(status), length, "Over Voltage; ");
    if (voltage_sag)
      length = buf_append_str(status, sizeof(status), length, "Voltage Sag; ");
    if (state1 & this->phase_loss_flags[phase])
      length = buf_append_str(status, sizeof(status), length, "Phase Loss; ");

    if (length != 0) {
      length -= 2;  // Remove the trailing separator.
      status[length] = '\0';
      ESP_LOGW(TAG, "%s: %s", LOG_STR_ARG(sensor->get_log_name()), status);
      sensor->publish_state(status, length);
    } else {
      sensor->publish_state("Okay");
    }
  }
}

PROGMEM_STRING_TABLE(FreqStatusStrings, "Normal", "HIGH", "LOW");

void ATM90E32Component::publish_freq_status_(uint16_t state1) {
  // HIGH wins when both bits are set
  const uint8_t idx = (state1 & ATM90E32_STATUS_S1_FREQHIST) ? 1 : (state1 & ATM90E32_STATUS_S1_FREQLOST) ? 2 : 0;
  if (idx == 0) {
    ESP_LOGD(TAG, "Frequency status: %s", LOG_STR_ARG(FreqStatusStrings::get_log_str(idx)));
  } else {
    ESP_LOGW(TAG, "Frequency status: %s", LOG_STR_ARG(FreqStatusStrings::get_log_str(idx)));
  }
  this->frequency_status_text_sensor_->publish_state(FreqStatusStrings::get_progmem_str(idx));
}

#endif

static uint16_t encode_threshold(float value) {
  if (!std::isfinite(value) || value > UINT16_MAX) {
    ESP_LOGW(TAG, "Threshold exceeds the 16-bit register range; clamping to 65535");
    return UINT16_MAX;
  }
  return static_cast<uint16_t>(std::round(std::max(value, 0.0f)));
}

// Datasheet equation (section "Power Quality Monitoring"): xxThRegValue =
// RmsRegValue * sqrt(2) / (VIgain / 2^14). RmsRegValue is in 0.01V for voltage and 0.001A for current.
static uint16_t calculate_threshold(float rms, float scale, uint16_t gain) {
  if (gain == 0)
    return 0;
  return encode_threshold(rms * scale * std::numbers::sqrt2_v<float> / (gain / 16384.0f));
}

uint16_t ATM90E32Component::calculate_voltage_threshold_from_volts(float voltage_rms, uint16_t ugain) {
  return calculate_threshold(voltage_rms, 100.0f, ugain);
}

uint16_t ATM90E32Component::calculate_current_threshold_from_amps(float current_rms, uint16_t igain) {
  return calculate_threshold(current_rms, 1000.0f, igain);
}

bool ATM90E32Component::validate_spi_read_(uint16_t expected, const char *context) {
  uint16_t last = this->read16_(ATM90E32_REGISTER_LASTSPIDATA);
  if (last != expected) {
    if (context != nullptr) {
      ESP_LOGW(TAG, "[%s] SPI read mismatch: expected 0x%04X, got 0x%04X", context, expected, last);
    } else {
      ESP_LOGW(TAG, "SPI read mismatch: expected 0x%04X, got 0x%04X", expected, last);
    }
    return false;
  }
  return true;
}

}  // namespace esphome::atm90e32
