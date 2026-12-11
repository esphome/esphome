#include "sx126x_test_helpers.h"

namespace esphome::sx126x::testing {

namespace {

// Codegen registers a plain function, so the test does too
unsigned callback_calls = 0;
size_t listener_packets_at_callback = 0;
std::vector<uint8_t> callback_packet;
float callback_rssi = 0;
float callback_snr = 0;
const PacketListener *ordered_listener = nullptr;

void on_packet(const ByteView &packet, const float &rssi, const float &snr) {
  callback_calls++;
  listener_packets_at_callback = ordered_listener->packets.size();
  callback_packet.assign(packet.begin(), packet.end());
  callback_rssi = rssi;
  callback_snr = snr;
}

}  // namespace

TEST(SX126xOnPacket, RunsOncePerPacketAfterTheListeners) {
  callback_calls = 0;
  RadioHardware hw;
  PacketListener listener;
  ordered_listener = &listener;
  hw.radio.register_listener(&listener);
  hw.radio.set_on_packet(on_packet);
  hw.configure(true, true);
  hw.irq = IRQ_RX_DONE;
  hw.radio.loop();
  ASSERT_EQ(callback_calls, 1u);
  EXPECT_EQ(listener_packets_at_callback, 1u);
  EXPECT_EQ(callback_packet, hw.packet);
  EXPECT_FLOAT_EQ(callback_rssi, -40.0f);
  EXPECT_FLOAT_EQ(callback_snr, 10.0f);
  hw.radio.loop();  // Nothing new arrived
  EXPECT_EQ(callback_calls, 1u);
  hw.packet = {0x44, 0x55};
  hw.irq = IRQ_RX_DONE;
  hw.radio.loop();
  EXPECT_EQ(callback_calls, 2u);
  EXPECT_EQ(listener_packets_at_callback, 2u);
  EXPECT_EQ(callback_packet, hw.packet);
  ordered_listener = nullptr;
}

// Safe mode skips the setter, so the slot stays empty
TEST(SX126xOnPacket, UnsetCallbackIsSkipped) {
  RadioHardware hw;
  PacketListener listener;
  hw.radio.register_listener(&listener);
  hw.configure(true, true);
  hw.irq = IRQ_RX_DONE;
  hw.radio.loop();
  ASSERT_EQ(listener.packets.size(), 1u);
  EXPECT_EQ(listener.packets[0], hw.packet);
}

}  // namespace esphome::sx126x::testing
