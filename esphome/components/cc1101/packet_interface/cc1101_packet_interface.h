#pragma once

#include <cmath>
#include <span>
#include <vector>

#include "esphome/components/cc1101/cc1101.h"
#include "esphome/components/packet_interface/radio_link.h"

namespace esphome::cc1101 {

/// Passes packets on in the form that a radio link takes.
class CC1101LinkListener : public CC1101Listener {
 public:
  void on_packet(const std::vector<uint8_t> &packet, float freq_offset, float rssi, uint8_t lqi) final {
    this->on_packet(packet, rssi, NAN);
  }
  virtual void on_packet(std::span<const uint8_t> packet, float rssi, float snr) = 0;
};

using CC1101PacketInterface =
    packet_interface::RadioLink<CC1101Component, CC1101LinkListener, CC1101Error, CC1101_MAX_PACKET_SIZE>;

}  // namespace esphome::cc1101
