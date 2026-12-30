#pragma once

#include "esphome/core/component.h"
#include "esphome/components/uart/uart.h"
#include "esphome/components/sensor/sensor.h"

namespace esphome::bl0939 {

// https://datasheet.lcsc.com/lcsc/2108071830_BL-Shanghai-Belling-BL0939_C2841044.pdf
// (unfortunately chinese, but the formulas can be easily understood)

// WA_CREEP reset value (datasheet section 2.4).
static constexpr uint8_t BL0939_DEFAULT_ANTI_CREEP_THRESHOLD = 0x0B;

// The datasheet has one set of formulas for direct mode (current shunt) and one for current transformer mode.

// Direct mode.
// Sonoff Dual R3 V2 has the exact same resistor values for the current shunts (RL=1miliOhm)
// and for the voltage divider (R1=0.51kOhm, R2=5*390kOhm)
// as in the manufacturer's reference circuit, so the same formulas were used here (Vref=1.218V)
static constexpr float BL0939_IREF = 324004 * 1 / 1.218;
static constexpr float BL0939_UREF = 79931 * 0.51 * 1000 / (1.218 * (5 * 390 + 0.51));
static constexpr float BL0939_PREF = 4046 * 1 * 0.51 * 1000 / (1.218 * 1.218 * (5 * 390 + 0.51));
static constexpr float BL0939_EREF = 3.6e6 * 4046 * 1 * 0.51 * 1000 / (1638.4 * 256 * 1.218 * 1.218 * (5 * 390 + 0.51));

// Current transformer mode.
// Values from the Seeed Studio XIAO 2-Channel Wi-Fi AC Energy Meter V1.0 schematic (Vref=1.218V).
// Current: 100A:50mA CT (2000:1) into a 0.6Ohm burden (2 * 0.3Ohm), so 0.3mV per primary amp.
// That is the same as a 0.3mOhm shunt in the direct mode formula.
// Voltage: ZMPT107-1 2mA:2mA voltage transformer with R2=5*22kOhm on the primary and R1=24.9Ohm on
// the secondary. The transformer isolates R1 from R2, so the divider is R1/R2 instead of R1/(R1+R2).
static constexpr float BL0939_IREF_CT = 324004 * 0.3 / 1.218;
static constexpr float BL0939_UREF_CT = 79931 * 24.9 * 1000 / (1.218 * 5 * 22000);
static constexpr float BL0939_PREF_CT = 4046 * 0.3 * 24.9 * 1000 / (1.218 * 1.218 * 5 * 22000);
static constexpr float BL0939_EREF_CT = 3.6e6 * 4046 * 0.3 * 24.9 * 1000 / (1638.4 * 256 * 1.218 * 1.218 * 5 * 22000);

// The phase angle registers count the time between the voltage and current zero crossings in steps of the
// 1 MHz sample clock: angle = 360 degrees * CORNER * f_mains / 1 MHz.
static constexpr float BL0939_CORNER_CLOCK_HZ = 1000000.0f;

enum class BL0939ReadState : uint8_t {
  BL0939_READ_STATE_IDLE = 0,
  BL0939_READ_STATE_PACKET,
  BL0939_READ_STATE_A_CORNER,
  BL0939_READ_STATE_B_CORNER,
};

enum class BL0939Mode : uint8_t {
  BL0939_MODE_DIRECT = 0,
  BL0939_MODE_CURRENT_TRANSFORMER = 1,
};

struct ube24_t {  // NOLINT(readability-identifier-naming,altera-struct-pack-align)
  uint8_t l;
  uint8_t m;
  uint8_t h;
} __attribute__((packed));

struct ube16_t {  // NOLINT(readability-identifier-naming,altera-struct-pack-align)
  uint8_t l;
  uint8_t h;
} __attribute__((packed));

struct sbe24_t {  // NOLINT(readability-identifier-naming,altera-struct-pack-align)
  uint8_t l;
  uint8_t m;
  int8_t h;
} __attribute__((packed));

// Caveat: All these values are big endian (low - middle - high)

union DataPacket {  // NOLINT(altera-struct-pack-align)
  uint8_t raw[35];
  struct {
    uint8_t frame_header;  // 0x55 according to docs
    ube24_t ia_fast_rms;
    ube24_t ia_rms;
    ube24_t ib_rms;
    ube24_t v_rms;
    ube24_t ib_fast_rms;
    sbe24_t a_watt;
    sbe24_t b_watt;
    sbe24_t cfa_cnt;
    sbe24_t cfb_cnt;
    ube16_t tps1;
    uint8_t RESERVED1;  // value of 0x00
    ube16_t tps2;
    uint8_t RESERVED2;  // value of 0x00
    uint8_t checksum;   // checksum
  };
} __attribute__((packed));

class BL0939 final : public PollingComponent, public uart::UARTDevice {
 public:
  // Power may be negative: the chip measures both directions
  SUB_SENSORS((voltage, "Voltage"), (current_1, "Current 1"), (current_2, "Current 2"), (active_power_1, "Power 1"),
              (active_power_2, "Power 2"), (energy_1, "Energy 1"), (energy_2, "Energy 2"), (energy_total, "Energy sum"),
              (internal_temperature, "Internal Temperature"), (phase_angle_1, "Phase Angle 1"),
              (phase_angle_2, "Phase Angle 2"), (power_factor_1, "Power Factor 1"), (power_factor_2, "Power Factor 2"))
  // Inline so a constant mode from codegen folds down to plain stores.
  void set_mode(BL0939Mode mode) {
    this->mode_ = mode;
    const bool current_transformer = mode == BL0939Mode::BL0939_MODE_CURRENT_TRANSFORMER;
    this->power_reference_ = current_transformer ? BL0939_PREF_CT : BL0939_PREF;
    this->voltage_reference_ = current_transformer ? BL0939_UREF_CT : BL0939_UREF;
    this->current_reference_ = current_transformer ? BL0939_IREF_CT : BL0939_IREF;
    this->energy_reference_ = current_transformer ? BL0939_EREF_CT : BL0939_EREF;
  }
  void set_anti_creep_threshold(uint8_t threshold) { this->anti_creep_threshold_ = threshold; }
  void set_line_frequency(uint8_t line_frequency) { this->line_frequency_ = line_frequency; }

  void loop() override;

  void update() override;
  void setup() override;
  void dump_config() override;

 protected:
  // Divide by this to turn into Watt
  float power_reference_ = BL0939_PREF;
  // Divide by this to turn into Volt
  float voltage_reference_ = BL0939_UREF;
  // Divide by this to turn into Ampere
  float current_reference_ = BL0939_IREF;
  // Divide by this to turn into kWh
  float energy_reference_ = BL0939_EREF;
  BL0939Mode mode_{BL0939Mode::BL0939_MODE_DIRECT};
  BL0939ReadState read_state_{BL0939ReadState::BL0939_READ_STATE_IDLE};
  uint8_t anti_creep_threshold_{BL0939_DEFAULT_ANTI_CREEP_THRESHOLD};
  uint8_t line_frequency_{50};
  // Bit 0 and 1: channel 1 and 2 had current in the last packet. Without current there is no phase angle.
  uint8_t channels_with_current_{0};

  static uint32_t to_uint32_t(ube24_t input);

  static int32_t to_int32_t(sbe24_t input);

  static bool validate_checksum(const DataPacket *data);

  bool received_package_(const DataPacket *data);
  bool read_packet_();
  bool read_corner_(uint8_t reg, uint8_t channel_bit, sensor::Sensor *phase_angle_sensor);
  void request_register_(uint8_t reg, BL0939ReadState next_state);
  void request_corner_b_or_finish_();
  void finish_read_(bool ok);
  void write_register_(uint8_t reg, uint8_t low, uint8_t middle, uint8_t high);
};
}  // namespace esphome::bl0939
