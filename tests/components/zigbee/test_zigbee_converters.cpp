// The host test manifest supplies these; clang-tidy does not.
#ifndef USE_ZIGBEE
#define USE_ZIGBEE
#endif
#ifndef USE_LIGHT
#define USE_LIGHT
#endif
#ifndef USE_LIGHT_BRIGHTNESS
#define USE_LIGHT_BRIGHTNESS
#endif

#include <gtest/gtest.h>

#include <cmath>
#include <limits>

#include "esphome/components/zigbee/zigbee_converters.h"

namespace esphome::zigbee::testing {

TEST(ZigbeeConverters, LevelToBrightness) {
  struct TestCase {
    uint8_t level;
    float brightness;
  };
  for (const TestCase test : {
           TestCase{0, std::numeric_limits<float>::min()},
           TestCase{1, std::numeric_limits<float>::min()},
           TestCase{128, 127.0f / 253.0f},
           TestCase{254, 1.0f},
       }) {
    EXPECT_FLOAT_EQ(level_to_brightness(test.level), test.brightness);
  }
  EXPECT_TRUE(std::isnan(level_to_brightness(255)));
}

TEST(ZigbeeConverters, BrightnessToLevel) {
  struct TestCase {
    float brightness;
    uint8_t level;
  };
  for (const TestCase test : {
           TestCase{0.0f, 1},
           TestCase{0.25f, 64},
           TestCase{0.5f, 128},
           TestCase{1.0f, 254},
       }) {
    EXPECT_EQ(brightness_to_level(test.brightness), test.level);
  }
  EXPECT_EQ(brightness_to_level(std::numeric_limits<float>::quiet_NaN()), 255);
}

TEST(ZigbeeConverters, FloatColorTemperature) {
  struct TestCase {
    float mireds;
    uint16_t expected;
  };
  for (const TestCase test : {
           TestCase{0.0f, 0},
           TestCase{0.999f, 0},
           TestCase{1.0f, 1},
           TestCase{250.6f, 251},
           TestCase{65279.0f, 65279},
           TestCase{65279.1f, 0},
       }) {
    EXPECT_EQ(convert_color_temp(test.mireds), test.expected);
  }
  EXPECT_EQ(convert_color_temp(std::numeric_limits<float>::quiet_NaN()), 0);
}

TEST(ZigbeeConverters, ZigbeeColorTemperature) {
  EXPECT_TRUE(std::isnan(convert_color_temp(static_cast<uint16_t>(0))));
  EXPECT_TRUE(std::isnan(convert_color_temp(static_cast<uint16_t>(0xFFFF))));
  EXPECT_FLOAT_EQ(convert_color_temp(static_cast<uint16_t>(1)), 1.0f);
  EXPECT_FLOAT_EQ(convert_color_temp(static_cast<uint16_t>(65279)), 65279.0f);
}

TEST(ZigbeeConverters, GetColorMode) {
  struct TestCase {
    light::ColorMode mode;
    bool has_xy;
    bool has_ct;
    uint8_t expected;
  };
  for (const TestCase test : {
           TestCase{light::ColorMode::RGB, true, true, ZB_COLOR_MODE_XY},
           TestCase{light::ColorMode::COLOR_TEMPERATURE, true, true, ZB_COLOR_MODE_COLOR_TEMPERATURE},
           TestCase{light::ColorMode::COLD_WARM_WHITE, true, true, ZB_COLOR_MODE_COLOR_TEMPERATURE},
           // a mode that uses color and white reports color temperature, like the attribute writes after a change
           TestCase{light::ColorMode::RGB_COLOR_TEMPERATURE, true, true, ZB_COLOR_MODE_COLOR_TEMPERATURE},
           TestCase{light::ColorMode::RGB_COLD_WARM_WHITE, true, true, ZB_COLOR_MODE_COLOR_TEMPERATURE},
           TestCase{light::ColorMode::BRIGHTNESS, true, true, ZB_COLOR_MODE_XY},
           // only the exposed attributes count
           TestCase{light::ColorMode::COLD_WARM_WHITE, true, false, ZB_COLOR_MODE_XY},
           TestCase{light::ColorMode::BRIGHTNESS, false, true, ZB_COLOR_MODE_COLOR_TEMPERATURE},
       }) {
    EXPECT_EQ(get_color_mode(test.mode, test.has_xy, test.has_ct), test.expected) << static_cast<int>(test.mode);
  }
}

TEST(ZigbeeConverters, TransitionTimeFromMs) {
  struct TestCase {
    uint32_t ms;
    uint16_t time;
  };
  for (const TestCase test : {
           TestCase{0, 0},
           TestCase{99, 0},
           TestCase{1000, 10},
           TestCase{6553400, 0xFFFE},
           // longer ones no longer wrap to a short transition
           TestCase{6553600, 0xFFFE},
           TestCase{UINT32_MAX, 0xFFFE},
       }) {
    EXPECT_EQ(transition_time_from_ms(test.ms), test.time) << test.ms;
  }
}

TEST(ZigbeeConverters, RgbToXy) {
  uint16_t x = 0;
  uint16_t y = 0;

  rgb_to_xy(0.0f, 0.0f, 0.0f, x, y);
  EXPECT_EQ(x, 0);
  EXPECT_EQ(y, 0);

  rgb_to_xy(1.0f, 0.0f, 0.0f, x, y);
  EXPECT_NEAR(x, 45904, 20);
  EXPECT_NEAR(y, 19502, 200);

  uint16_t clamped_x = 0;
  uint16_t clamped_y = 0;
  rgb_to_xy(-1.0f, 2.0f, -1.0f, clamped_x, clamped_y);
  rgb_to_xy(0.0f, 1.0f, 0.0f, x, y);
  EXPECT_EQ(clamped_x, x);
  EXPECT_EQ(clamped_y, y);
}

TEST(ZigbeeConverters, XyToRgbRejectsZeroY) {
  float red = 0.25f;
  float green = 0.5f;
  float blue = 0.75f;
  EXPECT_FALSE(xy_to_rgb(32768, 0, red, green, blue));
  EXPECT_FLOAT_EQ(red, 0.25f);
  EXPECT_FLOAT_EQ(green, 0.5f);
  EXPECT_FLOAT_EQ(blue, 0.75f);
}

TEST(ZigbeeConverters, XyToColorTemperature) {
  const auto to_zigbee = [](float value) { return static_cast<uint16_t>(std::lroundf(value * 65536.0f)); };

  EXPECT_NEAR(xy_to_ct(to_zigbee(0.3127f), to_zigbee(0.3290f), 1, 65279), 154, 2);
  EXPECT_NEAR(xy_to_ct(to_zigbee(0.4476f), to_zigbee(0.4074f), 1, 65279), 350, 8);
  EXPECT_EQ(xy_to_ct(to_zigbee(0.3127f), to_zigbee(0.3290f), 200, 300), 200);
  EXPECT_EQ(xy_to_ct(to_zigbee(0.4476f), to_zigbee(0.4074f), 200, 300), 300);
  EXPECT_EQ(xy_to_ct(32768, 0, 200, 300), 200);

  uint16_t x = 0;
  uint16_t y = 0;
  rgb_to_xy(1.0f, 0.0f, 0.0f, x, y);
  EXPECT_EQ(xy_to_ct(x, y, 153, 500), 500);

  rgb_to_xy(0.0f, 0.0f, 1.0f, x, y);
  EXPECT_EQ(xy_to_ct(x, y, 153, 500), 153);
}

TEST(ZigbeeConverters, RgbXyRoundTrip) {
  uint16_t x = 0;
  uint16_t y = 0;
  rgb_to_xy(1.0f, 0.0f, 0.0f, x, y);

  float red = 0.0f;
  float green = 0.0f;
  float blue = 0.0f;
  ASSERT_TRUE(xy_to_rgb(x, y, red, green, blue));

  // The 16-bit xy encoding introduces small conversion error, especially for saturated colors.
  EXPECT_NEAR(red, 1.0f, 0.03f);
  EXPECT_NEAR(green, 0.0f, 0.03f);
  EXPECT_NEAR(blue, 0.0f, 0.03f);
}

}  // namespace esphome::zigbee::testing
