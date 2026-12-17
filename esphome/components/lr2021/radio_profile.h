#pragma once

#include "lr2021_reg.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <span>

namespace esphome::lr2021 {

enum LR2021Bw : uint8_t {
  // LoRa
  LR2021_BW_7810,
  LR2021_BW_10420,
  LR2021_BW_15630,
  LR2021_BW_20830,
  LR2021_BW_31250,
  LR2021_BW_41670,
  LR2021_BW_62500,
  LR2021_BW_83330,
  LR2021_BW_101560,
  LR2021_BW_125000,
  LR2021_BW_203130,
  LR2021_BW_250000,
  LR2021_BW_406250,
  LR2021_BW_500000,
  LR2021_BW_812500,
  LR2021_BW_1000000,
  // FSK receiver bandwidths
  LR2021_BW_4800,
  LR2021_BW_5800,
  LR2021_BW_7400,
  LR2021_BW_9700,
  LR2021_BW_12000,
  LR2021_BW_14900,
  LR2021_BW_19200,
  LR2021_BW_23100,
  LR2021_BW_29800,
  LR2021_BW_38500,
  LR2021_BW_46300,
  LR2021_BW_59500,
  LR2021_BW_76900,
  LR2021_BW_92600,
  LR2021_BW_119000,
  LR2021_BW_153800,
  LR2021_BW_185200,
  LR2021_BW_238100,
  LR2021_BW_307700,
  LR2021_BW_370400,
  LR2021_BW_476200,
  LR2021_BW_555600,
  LR2021_BW_666700,
  LR2021_BW_769200,
  LR2021_BW_1111000,
  LR2021_BW_2222000,
  LR2021_BW_2666000,
  LR2021_BW_3076000,
  LR2021_BW_COUNT,
};
static constexpr uint8_t LR2021_BW_FIRST_FSK = LR2021_BW_4800;

// The settings to configure the radio with. Bounded sync storage makes profile copies allocation-free.
struct RadioProfile {
  uint32_t bitrate{0};
  uint32_t deviation{0};
  uint32_t frequency{0};
  uint32_t tcxo_delay{0};
  uint16_t crc_polynomial{0};
  uint16_t crc_initial{0};
  uint16_t whitening_initial{0};
  uint16_t preamble_detect{0};
  uint16_t preamble_size{0};
  LR2021Bw bandwidth{LR2021_BW_125000};
  uint8_t crc_size{0};
  uint8_t tcxo_voltage{TCXO_CTRL_NONE};
  uint8_t coding_rate{LORA_CR_4_5};
  uint8_t modulation{PACKET_TYPE_LORA};
  uint8_t pa_ramp{PA_RAMP_48};
  uint8_t shaping{NO_FILTER};
  uint8_t spreading_factor{7};
  int8_t pa_power{0};
  uint8_t payload_length{0};
  uint8_t regulator{REGULATOR_LDO};
  uint8_t rx_boost{0};
  uint8_t irq_dio{8};
  bool crc_enable{false};
  bool crc_inverted{false};
  bool whitening_enable{false};
  bool rx_start{false};
  std::array<uint8_t, 8> sync_value{};
  uint8_t sync_size{0};
  bool sync_valid{true};
  void set_sync_value(std::span<const uint8_t> bytes) {
    this->sync_valid = bytes.size() <= this->sync_value.size();
    if (!this->sync_valid) {
      return;
    }
    std::copy(bytes.begin(), bytes.end(), this->sync_value.begin());
    this->sync_size = bytes.size();
  }
  size_t max_packet_size() const { return this->payload_length > 0 ? this->payload_length : 255; }
};

// The parts of the last successfully applied profile that runtime operations read.
// The packet parameters are encoded once; sends only change their payload length.
struct AppliedProfile {
  uint32_t frequency{0};
  // How long a detected preamble is taken as the start of a packet, while no valid header or sync word has followed
  uint32_t preamble_hold_ms{0};
  std::array<uint8_t, 7> packet_params{};
  uint8_t packet_params_size{0};
  uint8_t payload_length{0};
  uint8_t modulation{PACKET_TYPE_LORA};
  uint8_t standby{STDBY_RC};
  uint8_t rx_boost{0};
  uint8_t irq_dio{8};
  uint8_t regulator{REGULATOR_LDO};
  uint8_t tcxo_voltage{TCXO_CTRL_NONE};
  uint32_t tcxo_delay{0};
  bool rx_start{false};
  // The time on air of the longest packet, rounded up
  uint32_t max_airtime_ms{0};
  // Whether the settings that only start() applies, after a reset, are the same
  bool same_startup(const RadioProfile &profile) const {
    return this->irq_dio == profile.irq_dio && this->regulator == profile.regulator &&
           this->tcxo_voltage == profile.tcxo_voltage && this->tcxo_delay == profile.tcxo_delay;
  }
  size_t max_packet_size() const { return this->payload_length > 0 ? this->payload_length : 255; }
};

}  // namespace esphome::lr2021
