#ifdef USE_HOST
#include "cc1101_test_helpers.h"

namespace esphome::cc1101::testing {

TEST(CC1101Transmit, WaitsForTheLongestPacket) {
  RadioHardware hw;
  hw.radio.call();
  hw.send_time = 2510;  // 63 bytes at 600 baud with Manchester coding and the longest preamble
  EXPECT_EQ(hw.radio.transmit_packet(Bytes(63)), CC1101Error::NONE);
  EXPECT_EQ(hw.state, State::RX);
}

TEST(CC1101Transmit, DoesNotWaitWhenAPacketIsTooShort) {
  RadioHardware hw;
  hw.radio.call();
  hw.radio.set_packet_length(8);
  const uint32_t start = millis();
  EXPECT_NE(hw.radio.transmit_packet({1, 2, 3, 4}), CC1101Error::NONE);
  EXPECT_LT(millis() - start, 500u);
  EXPECT_EQ(hw.state, State::RX);
}

}  // namespace esphome::cc1101::testing
#endif  // USE_HOST
