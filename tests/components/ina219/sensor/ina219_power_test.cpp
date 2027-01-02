#include <gtest/gtest.h>

#include "../common.h"

namespace esphome::ina219::testing {

static constexpr uint8_t REGISTER_POWER = 0x03;
static constexpr uint8_t REGISTER_CURRENT = 0x04;

struct PowerCase {
  uint16_t raw;
  float watts;
};

class INA219PowerTest : public ::testing::TestWithParam<PowerCase> {};

// SBOS448G 8.6.3.3: PD15 is a data bit (the current register has CSIGN there), 1.96 mW per count here
TEST_P(INA219PowerTest, PowerIsUnsigned) {
  Fixture f;
  f.bus.registers[REGISTER_POWER] = GetParam().raw;
  f.chip.update();
  EXPECT_NEAR(f.power.state, GetParam().watts, 1e-3f);
}

INSTANTIATE_TEST_SUITE_P(Registers, INA219PowerTest,
                         ::testing::Values(PowerCase{0x1766, 11.7404f}, PowerCase{0x8000, 64.22528f},
                                           // Full-scale current at 24 V: 32767 * 6000 / 5000 counts
                                           PowerCase{0x9998, 77.0672f}));

// Current stays signed while power stays positive
TEST(INA219SignTest, NegativeCurrentKeepsPowerPositive) {
  Fixture f;
  f.bus.registers[REGISTER_CURRENT] = 0xD8F0;  // -10000 counts
  f.bus.registers[REGISTER_POWER] = 0x1766;    // 5990 counts
  f.chip.update();
  EXPECT_NEAR(f.current.state, -0.98f, 1e-4f);
  EXPECT_NEAR(f.power.state, 11.7404f, 1e-3f);
}

}  // namespace esphome::ina219::testing
