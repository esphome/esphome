#include "sx126x_test_helpers.h"

namespace esphome::sx126x::testing {

// Written for the vector signature, as listeners were before it took a span
class LegacyListener : public SX126xListener {
 public:
  void on_packet(const std::vector<uint8_t> &packet, float rssi, float snr) override {
    this->packet = packet;
    this->rssi = rssi;
    this->snr = snr;
  }
  std::vector<uint8_t> packet;
  float rssi{};
  float snr{};
};

TEST(SX126xListener, LegacyVectorListenerStillReceives) {
  LegacyListener legacy;
  SX126xListener *listener = &legacy;
  const uint8_t data[] = {1, 2, 3};
  listener->on_packet(std::span<const uint8_t>(data), -50.0f, 7.5f);
  EXPECT_EQ(legacy.packet, (std::vector<uint8_t>{1, 2, 3}));
  EXPECT_EQ(legacy.rssi, -50.0f);
  EXPECT_EQ(legacy.snr, 7.5f);
}

}  // namespace esphome::sx126x::testing
