#include "../common.h"

#include <gtest/gtest.h>

namespace esphome::xiaomi_miscale::testing {

static float weight_of(uint8_t status, uint16_t raw) {
  XiaomiMiscale scale;
  sensor::Sensor weight;
  scale.set_address(ADDRESS);
  scale.set_weight_sensor(&weight);
  EXPECT_TRUE(scale.parse_device(advert(status, raw)));
  return weight.state;
}

TEST(XiaomiMiscale, V1Kilograms) { EXPECT_FLOAT_EQ(weight_of(0x22, 12000), 60.0f); }

// 120.00 and 142.50 jin, 1 jin = 0.5 kg
TEST(XiaomiMiscale, V1Jin) {
  EXPECT_FLOAT_EQ(weight_of(0x12, 12000), 60.0f);
  EXPECT_FLOAT_EQ(weight_of(0xB2, 14250), 71.25f);
}

TEST(XiaomiMiscale, V1Pounds) { EXPECT_FLOAT_EQ(weight_of(0x03, 10000), 45.3592f); }

}  // namespace esphome::xiaomi_miscale::testing
