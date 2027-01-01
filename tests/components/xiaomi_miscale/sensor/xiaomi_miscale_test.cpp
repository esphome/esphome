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

struct WeightCase {
  const char *name;
  uint8_t status;
  uint16_t raw;
  float kg;
};

class XiaomiMiscaleV1Weight : public ::testing::TestWithParam<WeightCase> {};

TEST_P(XiaomiMiscaleV1Weight, ConvertsToKilograms) {
  const auto &c = GetParam();
  EXPECT_FLOAT_EQ(weight_of(c.status, c.raw), c.kg);
}

// The scale sends kg x 200, jin x 100 (1 jin = 0.5 kg) or lb x 100
INSTANTIATE_TEST_SUITE_P(
    Units, XiaomiMiscaleV1Weight,
    ::testing::Values(WeightCase{"Kg22", 0x22, 12000, 60.0f}, WeightCase{"KgA2", 0xA2, 12000, 60.0f},
                      WeightCase{"Jin12", 0x12, 12000, 60.0f}, WeightCase{"JinB2", 0xB2, 14250, 71.25f},
                      WeightCase{"Lb03", 0x03, 10000, 45.3592f}, WeightCase{"LbB3", 0xB3, 10000, 45.3592f}),
    [](const ::testing::TestParamInfo<WeightCase> &info) { return info.param.name; });

}  // namespace esphome::xiaomi_miscale::testing
