#pragma once

#include "esphome/core/component.h"
#include "esphome/components/sx126x/sx126x.h"
#include "esphome/components/sx126x/sx126x_commands.h"
#include "esphome/components/packet_transport/packet_transport.h"
#include <vector>

namespace esphome::sx126x {

class SX126xTransport final : public packet_transport::PacketTransport, public Parented<SX126x>, public SX126xListener {
 public:
  void setup() override;
  void on_packet(std::span<const uint8_t> packet, float rssi, float snr) override;
  float get_setup_priority() const override { return setup_priority::AFTER_WIFI; }

 protected:
  void send_packet(const std::vector<uint8_t> &buf) const override;
  bool should_send() override { return true; }
  size_t get_max_packet_size() override { return this->parent_->get_max_packet_size(); }
  // The modulation or payload length can change at runtime; the receive buffer is this size
  size_t get_max_receive_size() override { return SX126X_MAX_PACKET_SIZE; }
};

}  // namespace esphome::sx126x
