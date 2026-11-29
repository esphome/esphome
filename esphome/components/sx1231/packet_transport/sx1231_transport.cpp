#include "sx1231_transport.h"

namespace esphome::sx1231 {

void SX1231Transport::setup() {
  PacketTransport::setup();
  this->parent_->register_listener(this);
}

void SX1231Transport::send_packet(const std::vector<uint8_t> &buf) const { this->parent_->transmit_packet(buf); }

void SX1231Transport::on_packet(std::span<const uint8_t> packet, float rssi, float snr) { this->process_(packet); }

}  // namespace esphome::sx1231
