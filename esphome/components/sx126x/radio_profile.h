#pragma once
#include "cc1101_framing.h"
#include "esphome/core/defines.h"
#include "sx126x_reg.h"
#include <array>
#include <span>
#include <algorithm>

namespace esphome::sx126x {
enum SX126xBw : uint8_t {
  // FSK
  SX126X_BW_4800,
  SX126X_BW_5800,
  SX126X_BW_7300,
  SX126X_BW_9700,
  SX126X_BW_11700,
  SX126X_BW_14600,
  SX126X_BW_19500,
  SX126X_BW_23400,
  SX126X_BW_29300,
  SX126X_BW_39000,
  SX126X_BW_46900,
  SX126X_BW_58600,
  SX126X_BW_78200,
  SX126X_BW_93800,
  SX126X_BW_117300,
  SX126X_BW_156200,
  SX126X_BW_187200,
  SX126X_BW_234300,
  SX126X_BW_312000,
  SX126X_BW_373600,
  SX126X_BW_467000,
  // LORA
  SX126X_BW_7810,
  SX126X_BW_10420,
  SX126X_BW_15630,
  SX126X_BW_20830,
  SX126X_BW_31250,
  SX126X_BW_41670,
  SX126X_BW_62500,
  SX126X_BW_125000,
  SX126X_BW_250000,
  SX126X_BW_500000,
};

// Requested settings are separate from the last successfully applied profile.
// Bounded sync storage makes profile snapshots allocation-free.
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
  SX126xBw bandwidth{SX126X_BW_125000};
  uint8_t crc_size{0};
  uint8_t tcxo_voltage{0};
  uint8_t coding_rate{0};
  uint8_t modulation{PACKET_TYPE_LORA};
  uint8_t pa_ramp{0};
  uint8_t shaping{0};
  uint8_t spreading_factor{0};
  int8_t pa_power{0};
  uint8_t payload_length{0};
  bool sx1261{false};
  bool crc_enable{false};
  bool crc_inverted{false};
  bool whitening_enable{false};
  bool rx_start{false};
  bool rx_boosted_gain{false};
  bool rf_switch{false};
  // FSK packets as a CC1101 sends them. This replaces payload_length, CRC and whitening.
  bool cc1101_framing{false};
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
};

// The parts of the last successfully applied profile that runtime operations read.
// SetPacketParams is encoded once; sends only change its payload length byte.
struct AppliedProfile {
  uint32_t frequency{0};
  // How long a detected preamble is taken as the start of a packet, while no valid header or sync word has followed
  uint32_t preamble_hold_ms{0};
  uint16_t first_byte_wait_us{0};  // Two byte times, CC1101 framing only
  std::array<uint8_t, 9> packet_params{};
  uint8_t packet_params_size{0};
  uint8_t payload_length{0};
  uint8_t modulation{PACKET_TYPE_LORA};
  bool rx_start{false};
  bool cc1101_framing{false};
  // Always false without the option, so that the compiler leaves its code out
  bool uses_cc1101_framing() const {
#ifdef USE_SX126X_CC1101_FRAMING
    return this->cc1101_framing;
#else
    return false;
#endif
  }
  size_t max_packet_size() const {
    if (this->uses_cc1101_framing())
      return CC1101_MAX_PAYLOAD_SIZE;
    return this->payload_length > 0 ? this->payload_length : 255;
  }
  // The payload length the chip is set to while it receives
  uint8_t receive_length() const { return this->uses_cc1101_framing() ? CC1101_RAW_SIZE : this->max_packet_size(); }
};
}  // namespace esphome::sx126x
