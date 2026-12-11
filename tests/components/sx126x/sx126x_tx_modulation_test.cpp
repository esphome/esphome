#include "sx126x_test_helpers.h"
#include <tuple>

namespace esphome::sx126x::testing {

// Datasheet section 15.1: bit 2 of register 0x0889 is clear for LoRa at 500 kHz and set for every other setting
static constexpr uint8_t TX_MODULATION_BIT = 0x04;

class SX126xTxModulation : public ::testing::TestWithParam<std::tuple<bool, SX126xBw, bool>> {};

TEST_P(SX126xTxModulation, SetsTheRegisterBeforeEachSend) {
  const auto [lora, bandwidth, expect_set] = GetParam();
  RadioHardware hw;
  hw.radio.set_modulation(lora ? PACKET_TYPE_LORA : PACKET_TYPE_GFSK);
  hw.radio.set_bandwidth(bandwidth);
  hw.radio.set_spreading_factor(7);
  hw.radio.set_bitrate(4800);
  hw.radio.call();
  ASSERT_FALSE(hw.radio.is_failed());
  // The value the chip holds as the send starts
  int at_tx = -1;
  hw.on_command = [&hw, &at_tx](uint8_t opcode) {
    if (opcode == RADIO_SET_TX) {
      at_tx = hw.tx_modulation;
    }
  };
  // Each send writes it, so a value the chip lost, here the opposite one, is corrected
  for (const uint8_t before : {uint8_t{0x0E}, uint8_t{0x0A}}) {
    hw.tx_modulation = before;
    at_tx = -1;
    ASSERT_EQ(hw.radio.transmit_packet(hw.packet), SX126xError::SX126X_ERROR_NONE);
    ASSERT_GE(at_tx, 0);
    EXPECT_EQ(at_tx & TX_MODULATION_BIT, expect_set ? TX_MODULATION_BIT : 0);
    // The other bits are left as they were
    EXPECT_EQ(at_tx & ~TX_MODULATION_BIT, before & ~TX_MODULATION_BIT);
  }
}

INSTANTIATE_TEST_SUITE_P(Bandwidths, SX126xTxModulation,
                         ::testing::Values(std::make_tuple(true, SX126X_BW_500000, false),
                                           std::make_tuple(true, SX126X_BW_250000, true),
                                           std::make_tuple(true, SX126X_BW_125000, true),
                                           std::make_tuple(false, SX126X_BW_467000, true)));

}  // namespace esphome::sx126x::testing
