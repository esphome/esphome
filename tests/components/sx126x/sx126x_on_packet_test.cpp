#include "sx126x_test_helpers.h"

namespace esphome::sx126x::testing {

namespace {

// Codegen registers a plain function, so the test does too
struct CallbackState {
  unsigned calls{0};
  size_t listener_packets{0};
  std::vector<uint8_t> packet;
  float rssi{0};
  float snr{0};
  const PacketListener *ordered_listener{nullptr};
};
CallbackState state;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

void on_packet(const ByteView &packet, const float &rssi, const float &snr) {
  state.calls++;
  state.listener_packets = state.ordered_listener->packets.size();
  state.packet.assign(packet.begin(), packet.end());
  state.rssi = rssi;
  state.snr = snr;
}

}  // namespace

TEST(SX126xOnPacket, RunsOncePerPacketAfterTheListeners) {
  state = {};
  RadioHardware hw;
  PacketListener listener;
  state.ordered_listener = &listener;
  hw.radio.register_listener(&listener);
  hw.radio.set_on_packet(on_packet);
  hw.configure(true, true);
  hw.irq = IRQ_RX_DONE;
  hw.radio.loop();
  ASSERT_EQ(state.calls, 1u);
  EXPECT_EQ(state.listener_packets, 1u);
  EXPECT_EQ(state.packet, hw.packet);
  EXPECT_FLOAT_EQ(state.rssi, -40.0f);
  EXPECT_FLOAT_EQ(state.snr, 10.0f);
  hw.radio.loop();  // Nothing new arrived
  EXPECT_EQ(state.calls, 1u);
  hw.packet = {0x44, 0x55};
  hw.irq = IRQ_RX_DONE;
  hw.radio.loop();
  EXPECT_EQ(state.calls, 2u);
  EXPECT_EQ(state.listener_packets, 2u);
  EXPECT_EQ(state.packet, hw.packet);
  state.ordered_listener = nullptr;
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
