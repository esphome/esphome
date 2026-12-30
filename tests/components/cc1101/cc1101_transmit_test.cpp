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

TEST(CC1101Transmit, RefusesAPacketThatDoesNotMatchTheFixedLength) {
  for (size_t len : {4, 12}) {
    SCOPED_TRACE(len);
    RadioHardware hw;
    hw.radio.call();
    hw.radio.set_packet_length(8);
    EXPECT_EQ(hw.radio.transmit_packet(Bytes(len)), CC1101Error::PARAMS);
    EXPECT_TRUE(hw.sent.empty());
    EXPECT_EQ(hw.state, State::RX);
  }
}

}  // namespace esphome::cc1101::testing
#endif  // USE_HOST
