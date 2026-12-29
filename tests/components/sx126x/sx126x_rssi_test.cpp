#include "sx126x_test_helpers.h"
#include <cmath>

namespace esphome::sx126x::testing {

TEST(SX126xRssi, ReadsTheChannelWhileListening) {
  RadioHardware hw;
  hw.configure(true, true);
  hw.rssi_inst = 221;
  EXPECT_FLOAT_EQ(hw.radio.get_rssi_instant(), -110.5f);
}

// During a packet the reading is the packet's power, not the noise floor
TEST(SX126xRssi, NotDuringAPacket) {
  RadioHardware hw;
  hw.configure(true, true);
  hw.rssi_inst = 100;
  hw.irq = IRQ_HEADER_VALID;
  EXPECT_TRUE(std::isnan(hw.radio.get_rssi_instant()));
}

TEST(SX126xRssi, NotWhileAsleep) {
  RadioHardware hw;
  hw.configure(true, false);
  hw.clear_trace();
  EXPECT_TRUE(std::isnan(hw.radio.get_rssi_instant()));
  EXPECT_TRUE(hw.transactions.empty());  // A sleeping radio is not woken to ask
}

TEST(SX126xRssi, NotAfterTheRadioIsPutToSleepOrStandby) {
  RadioHardware hw;
  hw.configure(true, true);
  hw.radio.set_mode_sleep(false);
  hw.clear_trace();
  EXPECT_TRUE(std::isnan(hw.radio.get_rssi_instant()));
  EXPECT_TRUE(hw.transactions.empty());
  hw.radio.set_mode_standby(STDBY_XOSC);
  hw.clear_trace();
  EXPECT_TRUE(std::isnan(hw.radio.get_rssi_instant()));
  EXPECT_TRUE(hw.transactions.empty());
}

TEST(SX126xRssi, ReadsAfterReceiveIsStartedByAnAction) {
  RadioHardware hw;
  hw.configure(true, false);
  hw.radio.set_mode_rx();
  hw.rssi_inst = 221;
  EXPECT_FLOAT_EQ(hw.radio.get_rssi_instant(), -110.5f);
}

static float rssi_at(RadioHardware &hw, uint32_t now) {
  LoopBlockingGuard clock{nullptr, nullptr, now};
  return hw.radio.get_rssi_instant();
}

// SF7 at 125 kHz with 8 preamble symbols: preamble, frame start, header and a symbol to spare take 22 ms
TEST(SX126xRssi, ADetectedPreambleHoldsUntilTheHeaderIsDue) {
  RadioHardware hw;
  hw.radio.set_preamble_size(8);
  hw.configure(true, true);
  hw.rssi_inst = 221;
  hw.irq = IRQ_PREAMBLE_DETECTED;
  EXPECT_TRUE(std::isnan(rssi_at(hw, 1000)));
  EXPECT_TRUE(std::isnan(rssi_at(hw, 1021)));
  EXPECT_EQ(hw.irq, IRQ_PREAMBLE_DETECTED);
  EXPECT_TRUE(std::isnan(rssi_at(hw, 1022)));
  EXPECT_EQ(hw.irq, 0);
  EXPECT_FLOAT_EQ(rssi_at(hw, 1023), -110.5f);
}

TEST(SX126xRssi, APreambleFollowedByAHeaderIsNotCleared) {
  RadioHardware hw;
  hw.configure(true, true);
  hw.irq = IRQ_PREAMBLE_DETECTED;
  EXPECT_TRUE(std::isnan(rssi_at(hw, 1000)));
  hw.irq |= IRQ_HEADER_VALID;
  EXPECT_TRUE(std::isnan(rssi_at(hw, 5000)));
  EXPECT_EQ(hw.irq, IRQ_PREAMBLE_DETECTED | IRQ_HEADER_VALID);
}

struct HoldCase {
  uint8_t modulation;
  uint8_t spreading_factor;
  SX126xBw bandwidth;
  uint16_t preamble_size;
  uint8_t payload_length;
  uint32_t bitrate;
  uint32_t expected_ms;
};

class SX126xPreambleHold : public ::testing::TestWithParam<HoldCase> {};

TEST_P(SX126xPreambleHold, CoversThePreambleAndHeaderOrSyncWord) {
  const HoldCase &c = GetParam();
  RadioProfile profile;
  profile.modulation = c.modulation;
  profile.spreading_factor = c.spreading_factor;
  profile.bandwidth = c.bandwidth;
  profile.preamble_size = c.preamble_size;
  profile.payload_length = c.payload_length;
  profile.bitrate = c.bitrate;
  profile.coding_rate = LORA_CR_4_5;
  profile.crc_enable = true;
  profile.sync_size = 2;
  EXPECT_EQ(SX126xCommands::preamble_hold_ms(profile), c.expected_ms);
}

INSTANTIATE_TEST_SUITE_P(Profiles, SX126xPreambleHold,
                         ::testing::Values(
                             // 21.25 symbols of 1.024 ms
                             HoldCase{PACKET_TYPE_LORA, 7, SX126X_BW_125000, 8, 0, 0, 22},
                             // 21.25 symbols of 32.768 ms
                             HoldCase{PACKET_TYPE_LORA, 12, SX126X_BW_125000, 8, 0, 0, 697},
                             // Implicit header, 3 bytes: 13.25 symbols before the payload, 13 payload symbols
                             HoldCase{PACKET_TYPE_LORA, 7, SX126X_BW_125000, 8, 3, 0, 27},
                             // 8 preamble, 2 sync and 1 spare byte at 4800 bps
                             HoldCase{PACKET_TYPE_GFSK, 0, SX126X_BW_4800, 8, 0, 4800, 19}));

TEST(SX126xRssi, NotWhileAReceivedPacketWaits) {
  RadioHardware hw;
  hw.configure(true, true);
  hw.irq = IRQ_RX_DONE;
  hw.clear_trace();
  EXPECT_TRUE(std::isnan(hw.radio.get_rssi_instant()));
  EXPECT_TRUE(hw.transactions.empty());
}

TEST(SX126xRssi, FailedReadIsNotANumber) {
  RadioHardware hw;
  hw.configure(true, true);
  hw.rssi_inst = 200;
  hw.clear_trace();
  hw.fail_at = 2;  // BUSY stays high for the RSSI read, after the IRQ read
  EXPECT_TRUE(std::isnan(hw.radio.get_rssi_instant()));
  hw.clear_trace();
  EXPECT_FLOAT_EQ(hw.radio.get_rssi_instant(), -100.0f);
}

}  // namespace esphome::sx126x::testing
