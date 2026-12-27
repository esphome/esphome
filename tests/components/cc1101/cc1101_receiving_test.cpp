#ifdef USE_HOST
#include "cc1101_test_helpers.h"

namespace esphome::cc1101::testing {

TEST(CC1101Receiving, FromTheSyncWordUntilThePacketIsRead) {
  RadioHardware hw;
  hw.radio.call();
  EXPECT_FALSE(hw.radio.is_receiving());
  hw.start_packet();
  EXPECT_TRUE(hw.radio.is_receiving());
  hw.end_packet({1, 2, 3});
  EXPECT_TRUE(hw.radio.is_receiving());
  hw.radio.loop();
  EXPECT_FALSE(hw.radio.is_receiving());
  EXPECT_EQ(hw.state, State::RX);
}

TEST(CC1101Receiving, NotAsleepOrWithoutPackets) {
  RadioHardware hw;
  hw.radio.call();
  hw.radio.power_down();
  EXPECT_FALSE(hw.radio.is_receiving());
  EXPECT_EQ(hw.state, State::SLEEP);  // Not woken by a read
  hw.radio.wake_up();
  hw.radio.set_packet_mode(false);
  hw.radio.begin_rx();
  hw.sfd = true;
  EXPECT_FALSE(hw.radio.is_receiving());
}

}  // namespace esphome::cc1101::testing
#endif  // USE_HOST
