#include "sx127x_test_helpers.h"

namespace esphome::sx127x::testing {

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

TEST(SX127xOnPacket, RunsOncePerPacketAfterTheListeners) {
  callback_calls = 0;
  RadioHardware hw;
  PacketListener listener;
  ordered_listener = &listener;
  hw.radio.register_listener(&listener);
  hw.radio.set_on_packet(on_packet);
  hw.configure(true, true);
  hw.receive({0x01, 0x02, 0x03});
  hw.radio.loop();
  ASSERT_EQ(callback_calls, 1u);
  EXPECT_EQ(listener_packets_at_callback, 1u);
  EXPECT_EQ(callback_packet, (std::vector<uint8_t>{0x01, 0x02, 0x03}));
  EXPECT_FLOAT_EQ(callback_rssi, 100.0f - 164.0f);
  EXPECT_FLOAT_EQ(callback_snr, 5.0f);
  hw.radio.loop();  // Nothing new arrived
  EXPECT_EQ(callback_calls, 1u);
  hw.receive({0x44, 0x55});
  hw.radio.loop();
  EXPECT_EQ(callback_calls, 2u);
  EXPECT_EQ(listener_packets_at_callback, 2u);
  EXPECT_EQ(callback_packet, (std::vector<uint8_t>{0x44, 0x55}));
  ordered_listener = nullptr;
}

// Safe mode skips the setter, so the slot stays empty
TEST(SX127xOnPacket, UnsetCallbackIsSkipped) {
  RadioHardware hw;
  PacketListener listener;
  hw.radio.register_listener(&listener);
  hw.configure(true, true);
  hw.receive({0x01, 0x02, 0x03});
  hw.radio.loop();
  ASSERT_EQ(listener.packets.size(), 1u);
  EXPECT_EQ(listener.packets[0], (std::vector<uint8_t>{0x01, 0x02, 0x03}));
}

}  // namespace esphome::sx127x::testing
