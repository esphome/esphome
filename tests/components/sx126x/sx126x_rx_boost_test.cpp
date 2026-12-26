#include "sx126x_test_helpers.h"
#include <algorithm>

namespace esphome::sx126x::testing {

namespace {

bool wrote_rx_boosted_gain(const std::vector<std::vector<uint8_t>> &transactions) {
  const std::vector<uint8_t> expected = {RADIO_WRITE_REGISTER, static_cast<uint8_t>(REG_RX_GAIN >> 8),
                                         static_cast<uint8_t>(REG_RX_GAIN), 0x96};
  return std::find(transactions.begin(), transactions.end(), expected) != transactions.end();
}

bool wrote_rx_boosted_gain_before_rx(const std::vector<std::vector<uint8_t>> &transactions) {
  const std::vector<uint8_t> expected = {RADIO_WRITE_REGISTER, static_cast<uint8_t>(REG_RX_GAIN >> 8),
                                         static_cast<uint8_t>(REG_RX_GAIN), 0x96};
  const auto gain_it = std::find(transactions.begin(), transactions.end(), expected);
  const auto rx_it = std::find_if(transactions.begin(), transactions.end(),
                                  [](const auto &cmd) { return !cmd.empty() && cmd[0] == RADIO_SET_RX; });
  return gain_it != transactions.end() && rx_it != transactions.end() && gain_it < rx_it;
}

}  // namespace

TEST(SX126xRxBoost, DefaultDoesNotWriteRxGainRegister) {
  RadioHardware hw;
  hw.configure(true, true);
  EXPECT_FALSE(wrote_rx_boosted_gain(hw.transactions));
}

TEST(SX126xRxBoost, EnabledWritesRxGainRegisterOnConfigure) {
  RadioHardware hw;
  hw.radio.set_rx_boosted_gain(true);
  hw.configure(true, true);
  EXPECT_TRUE(wrote_rx_boosted_gain_before_rx(hw.transactions));
}

TEST(SX126xRxBoost, ReappliesRxBoostedGainAfterWarmSleep) {
  RadioHardware hw;
  hw.radio.set_rx_boosted_gain(true);
  hw.configure(true, true);
  hw.radio.set_mode_sleep(false);
  hw.clear_trace();
  hw.radio.set_mode_rx();
  EXPECT_TRUE(wrote_rx_boosted_gain_before_rx(hw.transactions));
}

TEST(SX126xRxBoost, AppliesRxBoostedGainWhenRxStartsLater) {
  RadioHardware hw;
  hw.radio.set_rx_boosted_gain(true);
  hw.configure(true, false);
  EXPECT_FALSE(wrote_rx_boosted_gain(hw.transactions));
  hw.clear_trace();
  hw.radio.set_mode_rx();
  EXPECT_TRUE(wrote_rx_boosted_gain_before_rx(hw.transactions));
}

TEST(SX126xRxBoost, ReappliesRxBoostedGainAfterTransmit) {
  RadioHardware hw;
  TransmitListener listener;
  hw.radio.set_rx_boosted_gain(true);
  hw.configure(true, true);
  ASSERT_EQ(hw.radio.start_transmit_async(&listener, hw.packet), SX126xError::SX126X_ERROR_NONE);
  hw.clear_trace();
  hw.radio.loop();
  EXPECT_EQ(listener.results, (std::vector<SX126xError>{SX126xError::SX126X_ERROR_NONE}));
  EXPECT_TRUE(wrote_rx_boosted_gain_before_rx(hw.transactions));
}

TEST(SX126xRxBoost, ReappliesRxBoostedGainOnRetune) {
  RadioHardware hw;
  hw.radio.set_rx_boosted_gain(true);
  hw.configure(true, true);
  hw.clear_trace();
  hw.radio.retune(916400000);
  EXPECT_TRUE(wrote_rx_boosted_gain_before_rx(hw.transactions));
}

}  // namespace esphome::sx126x::testing
