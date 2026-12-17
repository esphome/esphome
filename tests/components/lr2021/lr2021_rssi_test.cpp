#include "lr2021_test_helpers.h"
#include <cmath>

namespace esphome::lr2021::testing {

static float rssi_at(RadioHardware &hw, uint32_t now) {
  LoopBlockingGuard clock{nullptr, nullptr, now};
  return hw.radio.get_rssi_instant();
}

TEST(LR2021Rssi, ReadsTheChannelPower) {
  RadioHardware hw;
  hw.configure();
  EXPECT_FLOAT_EQ(hw.radio.get_rssi_instant(), -100.0f);
}

// During a packet the reading is the packet's power, not the noise floor
TEST(LR2021Rssi, NotDuringAPacket) {
  RadioHardware hw;
  hw.configure();
  hw.irq = IRQ_PREAMBLE_DETECTED | IRQ_SYNC_HEADER_VALID;
  EXPECT_TRUE(std::isnan(hw.radio.get_rssi_instant()));
}

TEST(LR2021Rssi, NotWhileAsleep) {
  RadioHardware hw;
  hw.configure(true, false);
  hw.clear_trace();
  EXPECT_TRUE(std::isnan(hw.radio.get_rssi_instant()));
  EXPECT_TRUE(hw.commands.empty());  // A sleeping radio is not woken to ask
}

TEST(LR2021Rssi, NotWhileAReceivedPacketWaits) {
  RadioHardware hw;
  hw.configure();
  hw.irq = IRQ_RX_DONE;
  hw.clear_trace();
  EXPECT_TRUE(std::isnan(hw.radio.get_rssi_instant()));
  EXPECT_TRUE(hw.commands.empty());
}

// SF7 at 250 kHz with 8 preamble symbols: preamble, frame start, header and a symbol to spare take 11 ms
TEST(LR2021Rssi, ADetectedPreambleHoldsUntilTheHeaderIsDue) {
  RadioHardware hw;
  hw.configure();
  hw.irq = IRQ_PREAMBLE_DETECTED;
  EXPECT_TRUE(std::isnan(rssi_at(hw, 1000)));
  EXPECT_TRUE(std::isnan(rssi_at(hw, 1010)));
  EXPECT_EQ(hw.irq, IRQ_PREAMBLE_DETECTED);
  EXPECT_TRUE(std::isnan(rssi_at(hw, 1011)));
  EXPECT_EQ(hw.irq, 0u);
  EXPECT_FLOAT_EQ(rssi_at(hw, 1012), -100.0f);
}

TEST(LR2021Rssi, APreambleFollowedByAHeaderIsNotCleared) {
  RadioHardware hw;
  hw.configure();
  hw.irq = IRQ_PREAMBLE_DETECTED;
  EXPECT_TRUE(std::isnan(rssi_at(hw, 1000)));
  hw.irq |= IRQ_SYNC_HEADER_VALID;
  EXPECT_TRUE(std::isnan(rssi_at(hw, 5000)));
  EXPECT_EQ(hw.irq, IRQ_PREAMBLE_DETECTED | IRQ_SYNC_HEADER_VALID);
}

TEST(LR2021Rssi, TheNextPacketsPreambleHoldsAfresh) {
  RadioHardware hw;
  hw.configure();
  hw.irq = IRQ_PREAMBLE_DETECTED;
  EXPECT_TRUE(std::isnan(rssi_at(hw, 1000)));
  hw.irq |= IRQ_SYNC_HEADER_VALID;
  hw.receive({0x11, 0x22});
  hw.radio.loop();
  hw.irq = IRQ_PREAMBLE_DETECTED;
  EXPECT_TRUE(std::isnan(rssi_at(hw, 5000)));
  EXPECT_TRUE(std::isnan(rssi_at(hw, 5001)));
  EXPECT_EQ(hw.irq, IRQ_PREAMBLE_DETECTED);
}

struct HoldCase {
  uint8_t modulation;
  uint8_t spreading_factor;
  LR2021Bw bandwidth;
  uint16_t preamble_size;
  uint8_t payload_length;
  uint32_t bitrate;
  uint32_t expected_ms;
};

class LR2021PreambleHold : public ::testing::TestWithParam<HoldCase> {};

TEST_P(LR2021PreambleHold, CoversThePreambleAndHeaderOrSyncWord) {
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
  EXPECT_EQ(LR2021Commands::preamble_hold_ms(profile), c.expected_ms);
}

INSTANTIATE_TEST_SUITE_P(Profiles, LR2021PreambleHold,
                         ::testing::Values(
                             // 21.25 symbols of 1.024 ms
                             HoldCase{PACKET_TYPE_LORA, 7, LR2021_BW_125000, 8, 0, 0, 22},
                             // 21.25 symbols of 32.768 ms
                             HoldCase{PACKET_TYPE_LORA, 12, LR2021_BW_125000, 8, 0, 0, 697},
                             // Implicit header, 3 bytes: 13.25 symbols before the payload, 13 payload symbols
                             HoldCase{PACKET_TYPE_LORA, 7, LR2021_BW_125000, 8, 3, 0, 27},
                             // 8 preamble, 2 sync and 1 spare byte at 4800 bps
                             HoldCase{PACKET_TYPE_GFSK, 0, LR2021_BW_4800, 8, 0, 4800, 19}));

}  // namespace esphome::lr2021::testing
