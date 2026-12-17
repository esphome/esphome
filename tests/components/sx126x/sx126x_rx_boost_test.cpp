#include "sx126x_test_helpers.h"
#include <algorithm>

namespace esphome::sx126x::testing {

namespace {

bool wrote_rx_boosted_gain(const std::vector<std::vector<uint8_t>> &transactions) {
  const std::vector<uint8_t> expected = {RADIO_WRITE_REGISTER, static_cast<uint8_t>(REG_RX_GAIN >> 8),
                                         static_cast<uint8_t>(REG_RX_GAIN), 0x96};
  return std::find(transactions.begin(), transactions.end(), expected) != transactions.end();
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
  EXPECT_TRUE(wrote_rx_boosted_gain(hw.transactions));
}

TEST(SX126xRxBoost, ReappliesRxBoostedGainAfterWarmSleep) {
  RadioHardware hw;
  hw.radio.set_rx_boosted_gain(true);
  hw.configure(true, true);
  hw.radio.set_mode_sleep(false);
  hw.clear_trace();
  hw.radio.set_mode_rx();
  EXPECT_TRUE(wrote_rx_boosted_gain(hw.transactions));
}

TEST(SX126xRxBoost, AppliesRxBoostedGainWhenRxStartsLater) {
  RadioHardware hw;
  hw.radio.set_rx_boosted_gain(true);
  hw.configure(true, false);
  EXPECT_FALSE(wrote_rx_boosted_gain(hw.transactions));
  hw.clear_trace();
  hw.radio.set_mode_rx();
  EXPECT_TRUE(wrote_rx_boosted_gain(hw.transactions));
}

}  // namespace esphome::sx126x::testing
