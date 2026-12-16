#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <set>

#include "esphome/components/light/esp_color_correction.h"
#include "esphome/components/spi_led_strip/spi_led_strip.h"

namespace esphome::spi_led_strip::testing {

namespace {

using Frame = std::array<uint8_t, 4>;

Frame encode(uint16_t red, uint16_t green, uint16_t blue) {
  Frame frame{};
  encode_global_brightness(frame.data(), red, green, blue);
  return frame;
}

// The level the LED shows, on the 16-bit scale of the input
double shown(const Frame &frame, size_t byte) { return (frame[0] & 0x1F) / 31.0 * frame[byte] * 257.0; }

std::array<uint16_t, 256> build_gamma_table(double gamma) {
  std::array<uint16_t, 256> table{};
  for (int i = 1; i < 256; i++) {
    double raw = std::round(std::pow(i / 255.0, gamma) * 65535.0);
    table[i] = static_cast<uint16_t>(std::max(1.0, std::min(65535.0, raw)));
  }
  return table;
}

// Two LEDs between a start frame and an end frame, laid out as SpiLedStrip lays them out
struct StripFixture {
  explicit StripFixture(double gamma) : table(build_gamma_table(gamma)), accessor(&correction) {
    correction.set_gamma_table(table.data());
    buffer.fill(0xFF);
    std::fill_n(buffer.begin(), 4, 0);
    accessor.color_data = buffer.data() + 5;
    accessor.effect_data = effect_data.data();
  }
  Frame frame(int32_t index) const {
    Frame frame;
    std::copy_n(buffer.begin() + 4 + index * 4, 4, frame.begin());
    return frame;
  }
  std::array<uint16_t, 256> table;
  light::ESPColorCorrection correction;
  GlobalBrightnessColorAccessor accessor;
  std::array<uint8_t, 2 * 4 + 8> buffer{};
  std::array<uint8_t, 2> effect_data{};
};

}  // namespace

TEST(GlobalBrightness, BlackIsAllZero) { EXPECT_EQ(encode(0, 0, 0), (Frame{0xE0, 0, 0, 0})); }

TEST(GlobalBrightness, FullWhiteIsFullFrame) {
  EXPECT_EQ(encode(65535, 65535, 65535), (Frame{0xFF, 0xFF, 0xFF, 0xFF}));
}

TEST(GlobalBrightness, ChannelOrderIsBlueGreenRed) {
  EXPECT_EQ(encode(65535, 0, 0), (Frame{0xFF, 0, 0, 0xFF}));
  EXPECT_EQ(encode(0, 65535, 0), (Frame{0xFF, 0, 0xFF, 0}));
  EXPECT_EQ(encode(0, 0, 65535), (Frame{0xFF, 0xFF, 0, 0}));
}

// Where the peak needs the full global brightness, the levels are the 8-bit rounding the strip sends today
TEST(GlobalBrightness, FullGlobalBrightnessMatchesEightBitRounding) {
  for (uint32_t level = 0; level <= 65535; level++) {
    const Frame frame = encode(65535, level, 0);
    ASSERT_EQ(frame[0], 0xFF);
    ASSERT_EQ(frame[2], (level + 128) / 257) << "level=" << level;
  }
}

TEST(GlobalBrightness, SmallestGlobalBrightnessWithinHalfAStep) {
  for (uint32_t peak = 1; peak <= 65535; peak++) {
    const Frame frame = encode(peak, 0, 0);
    const uint8_t global = frame[0] & 0x1F;
    ASSERT_EQ(frame[0] & 0xE0, 0xE0);
    ASSERT_GE(global, 1);
    // A smaller global brightness could not have shown the peak within 255
    ASSERT_GT(peak * 31, 65535 * (global - 1)) << "peak=" << peak;
    // The shown level is the nearest step, except below the lowest step where a lit LED stays lit
    const double step = global / 31.0 * 257.0;
    if (peak >= step / 2) {
      ASSERT_LE(std::abs(shown(frame, 3) - peak), step / 2 + 1e-9) << "peak=" << peak;
    } else {
      ASSERT_EQ(frame[3], 1) << "peak=" << peak;
    }
  }
}

TEST(GlobalBrightness, StrongestChannelsStayLit) {
  EXPECT_EQ(encode(1, 0, 0), (Frame{0xE1, 0, 0, 1}));
  EXPECT_EQ(encode(1, 1, 0), (Frame{0xE1, 0, 1, 1}));
  // A trace of a weaker channel may round to 0
  EXPECT_EQ(encode(2, 1, 0), (Frame{0xE1, 0, 0, 1}));
}

TEST(GlobalBrightness, KeepsHueAtLowLevels) {
  // Red at twice green, far below the lowest 8-bit level: the ratio survives in the 8-bit levels
  const Frame frame = encode(1000, 500, 0);
  EXPECT_EQ(frame[0], 0xE1);
  EXPECT_EQ(frame[3], 121);
  EXPECT_EQ(frame[2], 60);
}

TEST(GlobalBrightnessAccessor, WritesOnlyItsOwnFrame) {
  StripFixture strip(2.8);
  strip.accessor.set(1, Color(255, 255, 255));
  EXPECT_EQ(strip.frame(1), (Frame{0xFF, 0xFF, 0xFF, 0xFF}));
  strip.accessor.set(1, Color(0, 0, 0));
  EXPECT_EQ(strip.frame(1), (Frame{0xE0, 0, 0, 0}));
  // The start frame, the other LED and the end frame are untouched
  EXPECT_EQ(strip.buffer[3], 0);
  EXPECT_EQ(strip.frame(0), (Frame{0xFF, 0xFF, 0xFF, 0xFF}));
  for (size_t i = 12; i < strip.buffer.size(); i++)
    EXPECT_EQ(strip.buffer[i], 0xFF) << "byte=" << i;
}

TEST(GlobalBrightnessAccessor, FullBrightnessMatchesCorrectedAccessor) {
  StripFixture strip(2.8);
  std::array<uint8_t, 16> reference_buffer{};
  light::CorrectedBufferColorAccessor reference(reference_buffer.data() + 5, nullptr,
                                                {2, 1, 0, light::ChannelColors::RESERVED_WHITE}, &strip.correction);
  for (int value = 0; value < 256; value++) {
    const Color color(255, value, 255 - value);
    strip.accessor.set(0, color);
    reference.set(0, color);
    const Frame frame = strip.frame(0);
    EXPECT_EQ(frame[0], 0xFF);
    EXPECT_TRUE(std::equal(frame.begin() + 1, frame.end(), reference_buffer.begin() + 5)) << "value=" << value;
  }
}

// Dimming white over the lowest tenth of the brightness range: the frames step far more finely than the 8-bit
// levels the strip sends today
TEST(GlobalBrightnessAccessor, FinerStepsAtLowBrightness) {
  StripFixture strip(2.8);
  std::set<Frame> frames;
  std::set<uint8_t> eight_bit_levels;
  for (int brightness = 1; brightness <= 25; brightness++) {
    strip.correction.set_local_brightness(brightness);
    strip.accessor.set(0, Color(255, 255, 255));
    frames.insert(strip.frame(0));
    eight_bit_levels.insert(strip.correction.color_correct_red(255));
  }
  EXPECT_LE(eight_bit_levels.size(), 2U);
  EXPECT_GE(frames.size(), 10U);
}

// Effects read a pixel back and write it again; that must not walk the pixel away, at any brightness and with
// colour correction
TEST(GlobalBrightnessAccessor, ReadBackIsStable) {
  for (const Color max_brightness : {Color(255, 255, 255), Color(204, 153, 255)}) {
    StripFixture strip(2.8);
    strip.correction.set_max_brightness(max_brightness);
    for (int brightness = 1; brightness < 256; brightness++) {
      strip.correction.set_local_brightness(brightness);
      for (int value = 0; value < 256; value++) {
        for (const Color color : {Color(value, value / 2, 0), Color(255 - value, value, 255)}) {
          strip.accessor.set(0, color);
          const Frame written = strip.frame(0);
          strip.accessor.set(0, strip.accessor.get(0));
          ASSERT_EQ(strip.frame(0), written) << "brightness=" << brightness << " value=" << value;
          for (uint8_t channel = COLOR_CHANNEL_R; channel <= COLOR_CHANNEL_B; channel++) {
            strip.accessor.set_channel(0, channel, strip.accessor.get_channel(0, channel));
            ASSERT_EQ(strip.frame(0), written)
                << "brightness=" << brightness << " value=" << value << " channel=" << int(channel);
          }
        }
      }
    }
  }
}

// Below the lowest step every lit channel shows the same level, so a copy must keep all of them lit
TEST(GlobalBrightnessAccessor, CopyKeepsTheLitChannelsBelowTheLowestStep) {
  StripFixture strip(2.8);
  strip.correction.set_max_brightness(Color(204, 153, 255));
  strip.correction.set_local_brightness(1);
  strip.accessor.set(0, Color(192, 255, 0));
  ASSERT_EQ(strip.frame(0), (Frame{0xE1, 0, 1, 1}));
  strip.accessor.set(0, strip.accessor.get(0));
  EXPECT_EQ(strip.frame(0), (Frame{0xE1, 0, 1, 1}));
}

// Every mix of red and green that can fall below the lowest step: all of them at the lowest brightnesses, and the
// low values at higher brightnesses
TEST(GlobalBrightnessAccessor, DarkPixelsReadBackStable) {
  int failures = 0;
  for (const Color max_brightness : {Color(255, 255, 255), Color(204, 153, 255)}) {
    StripFixture strip(2.8);
    strip.correction.set_max_brightness(max_brightness);
    for (const int brightness : {1, 2, 3, 4, 5, 6, 7, 8, 16, 32, 64, 128, 255}) {
      strip.correction.set_local_brightness(brightness);
      const int limit = brightness <= 8 ? 256 : 64;
      for (int red = 0; red < limit; red++) {
        for (int green = 0; green < limit; green++) {
          for (const int blue : {0, 100, 255}) {
            strip.accessor.set(0, Color(red, green, blue));
            const Frame written = strip.frame(0);
            strip.accessor.set(0, strip.accessor.get(0));
            bool ok = strip.frame(0) == written;
            for (uint8_t channel = COLOR_CHANNEL_R; ok && channel <= COLOR_CHANNEL_B; channel++) {
              strip.accessor.set_channel(0, channel, strip.accessor.get_channel(0, channel));
              ok = strip.frame(0) == written;
            }
            if (!ok && failures++ < 10) {
              ADD_FAILURE() << "max=" << int(max_brightness.r) << "," << int(max_brightness.g)
                            << " brightness=" << brightness << " color=" << red << "," << green << "," << blue;
            }
          }
        }
      }
    }
  }
  EXPECT_EQ(failures, 0);
}

// A copy must not turn a dim pixel black: the lit channels need values that still light one of them
TEST(GlobalBrightnessAccessor, CopyKeepsADimPixelLit) {
  StripFixture strip(2.8);
  strip.correction.set_max_brightness(Color(128, 127, 255));
  strip.correction.set_local_brightness(1);
  strip.accessor.set(0, Color(74, 239, 139));
  ASSERT_EQ(strip.frame(0), (Frame{0xE1, 1, 1, 0}));
  strip.accessor.set(0, strip.accessor.get(0));
  EXPECT_EQ(strip.frame(0), (Frame{0xE1, 1, 1, 0}));
}

// Pixels near the lowest step read back stable across gammas and colour corrections, with random colours
TEST(GlobalBrightnessAccessor, DimPixelsReadBackStableAcrossCorrections) {
  int failures = 0;
  uint32_t seed = 1;
  const auto next = [&seed]() {
    seed = seed * 1664525 + 1013904223;
    return static_cast<uint8_t>(seed >> 24);
  };
  for (const double gamma : {1.8, 2.0, 2.2, 2.5, 2.8}) {
    StripFixture strip(gamma);
    for (const Color max_brightness : {Color(255, 255, 255), Color(204, 153, 255), Color(128, 127, 255),
                                       Color(255, 64, 32), Color(100, 200, 150), Color(1, 255, 2)}) {
      strip.correction.set_max_brightness(max_brightness);
      for (const int brightness : {1, 2, 3, 4, 6, 8, 12, 16, 32, 64}) {
        strip.correction.set_local_brightness(brightness);
        for (int i = 0; i < 3000; i++) {
          // Low values more often at higher brightness, where only they fall below the lowest step
          const uint8_t mask = brightness <= 8 ? 0xFF : 0x3F;
          const Color color(next() & mask, next() & mask, next() & mask);
          strip.accessor.set(0, color);
          const Frame written = strip.frame(0);
          strip.accessor.set(0, strip.accessor.get(0));
          bool ok = strip.frame(0) == written;
          for (uint8_t channel = COLOR_CHANNEL_R; ok && channel <= COLOR_CHANNEL_B; channel++) {
            strip.accessor.set_channel(0, channel, strip.accessor.get_channel(0, channel));
            ok = strip.frame(0) == written;
          }
          if (!ok && failures++ < 10) {
            ADD_FAILURE() << "gamma=" << gamma << " max=" << int(max_brightness.r) << "," << int(max_brightness.g)
                          << "," << int(max_brightness.b) << " brightness=" << brightness << " color=" << int(color.r)
                          << "," << int(color.g) << "," << int(color.b);
          }
        }
      }
    }
  }
  EXPECT_EQ(failures, 0);
}

// Below the lowest step the strongest channel stays lit and a weaker one does not, as the 8-bit path does it
TEST(GlobalBrightnessAccessor, KeepsTheStrongestChannelBelowTheLowestStep) {
  StripFixture strip(2.8);
  strip.correction.set_local_brightness(1);
  strip.accessor.set(0, Color(255, 130, 0));
  EXPECT_EQ(strip.frame(0), (Frame{0xE1, 0, 0, 1}));
  strip.accessor.set(0, Color(255, 255, 0));
  EXPECT_EQ(strip.frame(0), (Frame{0xE1, 0, 1, 1}));
}

TEST(GlobalBrightnessAccessor, SetChannelLightsTheNewStrongestChannel) {
  StripFixture strip(2.8);
  strip.correction.set_local_brightness(1);
  strip.accessor.set(0, Color(0, 0, 0));
  strip.accessor.set_channel(0, COLOR_CHANNEL_G, 130);
  strip.accessor.set_channel(0, COLOR_CHANNEL_R, 255);
  EXPECT_EQ(strip.frame(0)[3], 1);
}

TEST(GlobalBrightnessAccessor, SetChannelRawKeepsTheOthers) {
  StripFixture strip(2.8);
  strip.accessor.set(0, Color(1, 0, 0));
  ASSERT_EQ(strip.frame(0), (Frame{0xE1, 0, 0, 1}));
  strip.accessor.set_channel_raw(0, COLOR_CHANNEL_G, 0);
  EXPECT_EQ(strip.frame(0), (Frame{0xE1, 0, 0, 1}));
  // A raw level reads back as written, and the untouched channel keeps its level
  for (int raw = 0; raw < 256; raw++) {
    strip.accessor.set_raw(0, Color(40, 0, 0));
    strip.accessor.set_channel_raw(0, COLOR_CHANNEL_G, raw);
    ASSERT_EQ(strip.accessor.get_channel_raw(0, COLOR_CHANNEL_G), raw) << "raw=" << raw;
    ASSERT_EQ(strip.accessor.get_channel_raw(0, COLOR_CHANNEL_R), 40) << "raw=" << raw;
  }
}

TEST(GlobalBrightnessAccessor, RawLevelsAreFullScale) {
  StripFixture strip(2.8);
  strip.accessor.set_raw(0, Color(10, 20, 30));
  EXPECT_EQ(strip.frame(0), (Frame{0xFF, 30, 20, 10}));
  EXPECT_EQ(strip.accessor.get_raw(0), Color(10, 20, 30));
  // At a lower global brightness a lit channel reads as at least 1
  strip.accessor.set(0, Color(1, 0, 0));
  EXPECT_EQ(strip.accessor.get_raw(0), Color(1, 0, 0));
  EXPECT_EQ(strip.accessor.get_channel_raw(0, COLOR_CHANNEL_W), 0);
}

TEST(GlobalBrightnessAccessor, SetChannelKeepsTheOthers) {
  StripFixture strip(1.0);
  strip.accessor.set(0, Color(200, 100, 0));
  strip.accessor.set_channel(0, COLOR_CHANNEL_B, 50);
  EXPECT_EQ(strip.accessor.get(0), Color(200, 100, 50));
}

}  // namespace esphome::spi_led_strip::testing
