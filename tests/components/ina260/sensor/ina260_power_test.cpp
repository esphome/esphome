#include <gtest/gtest.h>

#include "../common.h"

namespace esphome::ina260::testing {

// SBOS656C 8.5.1, Table 1: 12.5 A, 11.98 V and 149.75 W
TEST(INA260PowerTest, DatasheetExample) {
  Fixture f;
  f.bus.registers[0x01] = 0x2710;
  f.bus.registers[0x02] = 0x2570;
  f.bus.registers[0x03] = 0x3A7F;
  f.chip.update();
  EXPECT_FLOAT_EQ(f.current.state, 12.5f);
  EXPECT_FLOAT_EQ(f.bus_voltage.state, 11.98f);
  EXPECT_FLOAT_EQ(f.power.state, 149.75f);
}

// SBOS656C 8.6.4: power is always positive, and the register goes up to A3D7h (419.43 W)
TEST(INA260PowerTest, PowerAbove32767CountsStaysPositive) {
  Fixture f;
  // 14 A at 24 V is 336 W, 33600 counts of 10 mW
  f.bus.registers[0x01] = 11200;
  f.bus.registers[0x02] = 19200;
  f.bus.registers[0x03] = 33600;
  f.chip.update();
  EXPECT_FLOAT_EQ(f.current.state, 14.0f);
  EXPECT_FLOAT_EQ(f.bus_voltage.state, 24.0f);
  EXPECT_FLOAT_EQ(f.power.state, 336.0f);

  f.bus.registers[0x03] = 0xA3D7;
  f.chip.update();
  EXPECT_FLOAT_EQ(f.power.state, 419.43f);
}

// Current is two's complement, power stays positive
TEST(INA260PowerTest, NegativeCurrentPositivePower) {
  Fixture f;
  f.bus.registers[0x01] = static_cast<uint16_t>(-8000);
  f.bus.registers[0x02] = 9600;
  f.bus.registers[0x03] = 12000;
  f.chip.update();
  EXPECT_FLOAT_EQ(f.current.state, -10.0f);
  EXPECT_FLOAT_EQ(f.power.state, 120.0f);
}

}  // namespace esphome::ina260::testing
