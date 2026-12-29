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

/// Runs an action on the radio from its packet listener, as an on_packet automation does.
class ActionListener : public CC1101Listener {
 public:
  ActionListener(CC1101Component *radio, void (CC1101Component::*action)()) : radio_(radio), action_(action) {}
  void on_packet(const std::vector<uint8_t> &packet, float freq_offset, float rssi, uint8_t lqi) override {
    (this->radio_->*this->action_)();
  }

 protected:
  CC1101Component *radio_;
  void (CC1101Component::*action_)();
};

struct ListenerAction {
  void (CC1101Component::*action)();
  State expected;
};

class CC1101ListenerAction : public ::testing::TestWithParam<ListenerAction> {};

TEST_P(CC1101ListenerAction, TheRadioStaysAsTheListenerLeftIt) {
  RadioHardware hw;
  hw.radio.call();
  ActionListener listener(&hw.radio, GetParam().action);
  hw.radio.register_listener(&listener);
  hw.start_packet();
  hw.end_packet({1, 2, 3});
  hw.radio.loop();
  EXPECT_EQ(hw.state, GetParam().expected);
}

INSTANTIATE_TEST_SUITE_P(Actions, CC1101ListenerAction,
                         ::testing::Values(ListenerAction{&CC1101Component::set_idle, State::IDLE},
                                           ListenerAction{&CC1101Component::power_down, State::SLEEP}));

}  // namespace esphome::cc1101::testing
#endif  // USE_HOST
