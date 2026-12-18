#include "sx127x_test_helpers.h"

namespace esphome::sx127x::testing {

// Values from the datasheet formulas for the RadioHardware defaults (433.92 MHz, 4800 bps,
// 5 kHz deviation, 8 symbol preamble), independent of the code under test
static constexpr uint16_t BITRATE = 0x1A0B;  // 32 MHz / 4800, rounded
static constexpr uint16_t FDEV = 0x0051;     // 5000 * 2^19 / 32 MHz
static constexpr uint16_t PREAMBLE = 8;

static uint32_t reg16(const RadioHardware &hw, uint8_t msb) { return (hw.regs[msb] << 8) | hw.regs[msb + 1]; }

TEST(SX127xRegisters, FskWritesEachByteOfTheMultiByteSettings) {
  RadioHardware hw;
  hw.configure(false, false);
  EXPECT_EQ(hw.frf(), DEFAULT_FRF);
  EXPECT_EQ(reg16(hw, REG_BITRATE_MSB), BITRATE);
  EXPECT_EQ(reg16(hw, REG_FDEV_MSB), FDEV);
  EXPECT_EQ(reg16(hw, REG_PREAMBLE_SIZE_MSB), PREAMBLE);
}

TEST(SX127xRegisters, LoraWritesEachByteOfTheMultiByteSettings) {
  RadioHardware hw;
  hw.configure(true, false);
  EXPECT_EQ(hw.frf(), DEFAULT_FRF);
  EXPECT_EQ(reg16(hw, REG_PREAMBLE_LEN_MSB), PREAMBLE);
}

struct HighBandwidthCase {
  SX127xBw bandwidth;
  uint32_t frequency;
  uint8_t optimize_1;  // Register 0x36; 0 means not written
  uint8_t optimize_2;  // Register 0x3A; 0 means not written
};

// Errata note section 2.1
class SX127xHighBandwidth : public ::testing::TestWithParam<HighBandwidthCase> {};

TEST_P(SX127xHighBandwidth, LoraAppliesTheErrataSettings) {
  const auto &param = GetParam();
  RadioHardware hw;
  hw.apply_settings(true, false, 0);
  hw.radio.set_bandwidth(param.bandwidth);
  hw.radio.set_frequency(param.frequency);
  hw.radio.call();
  ASSERT_FALSE(hw.radio.is_failed());
  // The chip default is kept unless a value is expected
  EXPECT_EQ(hw.writes[REG_HIGH_BW_OPTIMIZE_1], param.optimize_1 ? 1u : 0u);
  EXPECT_EQ(hw.writes[REG_HIGH_BW_OPTIMIZE_2], param.optimize_2 ? 1u : 0u);
  if (param.optimize_1) {
    EXPECT_EQ(hw.regs[REG_HIGH_BW_OPTIMIZE_1], param.optimize_1);
  }
  if (param.optimize_2) {
    EXPECT_EQ(hw.regs[REG_HIGH_BW_OPTIMIZE_2], param.optimize_2);
  }
}

INSTANTIATE_TEST_SUITE_P(BandsAndBandwidths, SX127xHighBandwidth,
                         ::testing::Values(HighBandwidthCase{SX127X_BW_500_0, 915000000, 0x02, 0x64},
                                           HighBandwidthCase{SX127X_BW_500_0, 868000000, 0x02, 0x64},
                                           HighBandwidthCase{SX127X_BW_500_0, 433920000, 0x02, 0x7F},
                                           HighBandwidthCase{SX127X_BW_500_0, 169000000, 0x03, 0},
                                           HighBandwidthCase{SX127X_BW_250_0, 915000000, 0, 0},
                                           HighBandwidthCase{SX127X_BW_125_0, 433920000, 0, 0}));

TEST(SX127xHighBandwidth, RetuneToAnotherBandUpdatesTheSettings) {
  RadioHardware hw;
  hw.apply_settings(true, true, 0);
  hw.radio.set_bandwidth(SX127X_BW_500_0);
  hw.radio.call();
  ASSERT_EQ(hw.regs[REG_HIGH_BW_OPTIMIZE_2], 0x7F);
  hw.radio.retune(915000000);
  EXPECT_EQ(hw.regs[REG_HIGH_BW_OPTIMIZE_1], 0x02);
  EXPECT_EQ(hw.regs[REG_HIGH_BW_OPTIMIZE_2], 0x64);
  EXPECT_TRUE(hw.receiving());
}

// A bandwidth set without call() is not on the chip yet, so retune() follows the bandwidth the chip is using
TEST(SX127xHighBandwidth, RetuneIgnoresAStagedBandwidth) {
  RadioHardware hw;
  hw.apply_settings(true, true, 0);
  hw.radio.set_bandwidth(SX127X_BW_500_0);
  hw.radio.call();
  hw.radio.set_bandwidth(SX127X_BW_125_0);
  hw.radio.retune(915000000);
  EXPECT_EQ(hw.regs[REG_HIGH_BW_OPTIMIZE_1], 0x02);
  EXPECT_EQ(hw.regs[REG_HIGH_BW_OPTIMIZE_2], 0x64);
}

TEST(SX127xHighBandwidth, RetuneIgnoresAStaged500kHz) {
  RadioHardware hw;
  hw.apply_settings(true, true, 0);
  hw.radio.set_bandwidth(SX127X_BW_125_0);
  hw.radio.call();
  hw.radio.set_bandwidth(SX127X_BW_500_0);
  hw.radio.retune(915000000);
  EXPECT_EQ(hw.writes[REG_HIGH_BW_OPTIMIZE_1], 0u);
  EXPECT_EQ(hw.writes[REG_HIGH_BW_OPTIMIZE_2], 0u);
}

}  // namespace esphome::sx127x::testing
