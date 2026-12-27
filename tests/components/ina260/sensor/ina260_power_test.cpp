#include <gtest/gtest.h>

#include "../common.h"

namespace esphome::ina260::testing {

struct PowerCase {
  uint16_t raw;
  float watts;
};

class INA260PowerTest : public ::testing::TestWithParam<PowerCase> {};

// SBOS656C 8.6.4: power is always positive, 10 mW per count, up to A3D7h (419.43 W)
TEST_P(INA260PowerTest, PowerIsUnsigned) {
  Fixture f;
  f.bus.registers[0x03] = GetParam().raw;
  f.chip.update();
  EXPECT_FLOAT_EQ(f.power.state, GetParam().watts);
}

INSTANTIATE_TEST_SUITE_P(Registers, INA260PowerTest,
                         ::testing::Values(PowerCase{0x3A7F, 149.75f},  // SBOS656C 8.5.1, Table 1
                                           PowerCase{0x8000, 327.68f}, PowerCase{0xA3D7, 419.43f}));

}  // namespace esphome::ina260::testing
