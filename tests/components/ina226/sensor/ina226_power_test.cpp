#include <gtest/gtest.h>

#include "../common.h"

namespace esphome::ina226::testing {

struct PowerCase {
  uint16_t raw;
  float watts;
};

class INA226PowerTest : public ::testing::TestWithParam<PowerCase> {};

// SBOS547C 7.1.4: PD15 is a data bit (the current register has CSIGN there), 25 mW per count here
TEST_P(INA226PowerTest, PowerIsUnsigned) {
  Fixture f;
  f.bus.registers[0x03] = GetParam().raw;
  f.chip.update();
  EXPECT_FLOAT_EQ(f.power.state, GetParam().watts);
}

INSTANTIATE_TEST_SUITE_P(Registers, INA226PowerTest,
                         ::testing::Values(PowerCase{0x12B8, 119.8f},  // SBOS547C Table 6-1
                                           PowerCase{0x8000, 819.2f},
                                           // Full-scale current at 36 V: 32767 * 28800 / 20000 counts
                                           PowerCase{0xB850, 1179.6f}));

// Current stays signed while power stays positive
TEST(INA226SignTest, NegativeCurrentKeepsPowerPositive) {
  Fixture f;
  f.bus.registers[0x04] = 0xD8F0;  // -10000 counts
  f.bus.registers[0x03] = 0x12B8;  // 4792 counts
  f.chip.update();
  EXPECT_FLOAT_EQ(f.current.state, -10.0f);
  EXPECT_FLOAT_EQ(f.power.state, 119.8f);
}

}  // namespace esphome::ina226::testing
