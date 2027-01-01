#ifdef USE_HOST

#include <gtest/gtest.h>

#include "esphome/components/ltr501/ltr501.h"

namespace esphome::ltr501::testing {

class LTR501Test : public ::testing::Test {
 protected:
  float lux_(uint16_t ch0, uint16_t ch1, AlsGain501 gain, IntegrationTime501 time) {
    LTRAlsPs501Component::AlsReadings data;
    data.ch0 = ch0;
    data.ch1 = ch1;
    data.gain = gain;
    data.integration_time = time;
    this->sensor_.apply_lux_calculation_(data);
    return data.lux;
  }

  LTRAlsPs501Component sensor_;
};

// Datasheet: dynamic range 2 (gain bit 0) is 1 lux/count, dynamic range 1 (gain bit 1) is 0.005 lux/count,
// so the same counts are 200 times less light in the high gain range.
TEST_F(LTR501Test, HighGainIs200TimesTheLowGain) {
  const float low = this->lux_(1000, 0, AlsGain501::GAIN_1, INTEGRATION_TIME_100MS);
  const float high = this->lux_(1000, 0, AlsGain501::GAIN_150, INTEGRATION_TIME_100MS);
  EXPECT_FLOAT_EQ(low, 1774.3f);
  EXPECT_FLOAT_EQ(high, 1774.3f / 200.0f);
}

TEST_F(LTR501Test, HighGainLongerIntegrationScales) {
  // ch1 / (ch0 + ch1) = 0.5 uses 3.7725 * ch0 - 1.3363 * ch1
  const float lux = this->lux_(2000, 2000, AlsGain501::GAIN_150, INTEGRATION_TIME_400MS);
  EXPECT_FLOAT_EQ(lux, (3.7725f * 2000 - 1.3363f * 2000) / 200.0f / 4.0f);
}

}  // namespace esphome::ltr501::testing

#endif  // USE_HOST
