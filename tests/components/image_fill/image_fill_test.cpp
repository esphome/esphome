#include <gtest/gtest.h>

#include <array>

#include "esphome/components/image_fill/image_fill.h"

namespace esphome::image_fill::testing {

static constexpr std::array<uint8_t, 256> identity_lut() {
  std::array<uint8_t, 256> lut{};
  for (int i = 0; i < 256; i++)
    lut[i] = i;
  return lut;
}
static constexpr std::array<uint8_t, 256> IDENTITY = identity_lut();

TEST(ImageFill, NormalizesAfterInversion) {
  EXPECT_FLOAT_EQ(normalized_value(51, false, 0.0f, 255.0f), 0.2f);
  EXPECT_FLOAT_EQ(normalized_value(51, true, 0.0f, 1.0f), 204.0f);
  EXPECT_FLOAT_EQ(normalized_value(0, false, 127.5f, 127.5f), -1.0f);
  EXPECT_FLOAT_EQ(normalized_value(255, false, 127.5f, 127.5f), 1.0f);
}

TEST(ImageFill, AddsTheZeroPointAfterRounding) {
  // 1 / 2 rounds away from zero to 1; adding -128 first would round -127.5 to -128
  EXPECT_EQ(quantized_value(1.0f, 2.0f, -128, -128, 127), -127);
}

TEST(ImageFill, SaturatesAtTheLimitsOfTheTensorType) {
  EXPECT_EQ(quantized_value(1.0f, 1e-30f, -128, -128, 127), 127);
  EXPECT_EQ(quantized_value(-1.0f, 1e-30f, 0, 0, 255), 0);
  // A zero scale counts as 1
  EXPECT_EQ(quantized_value(7.0f, 0.0f, 0, 0, 255), 7);
}

TEST(ImageFill, LeavesHalvesForTheRuntimeToRound) {
  // Pixels 127 and 128 with mean 127.5, std 128 and exponent -7 sit exactly between two steps
  const float scale = 1.0f / 128.0f;
  EXPECT_EQ(scaled_value(normalized_value(128, false, 127.5f, 128.0f), scale, 0, -128, 127), 0.5f);
  EXPECT_EQ(scaled_value(normalized_value(127, false, 127.5f, 128.0f), scale, 0, -128, 127), -0.5f);
}

TEST(ImageFill, CopiesAFrameOfTheTensorSizeAndSwapsForBgr) {
  const uint8_t src[6] = {1, 2, 3, 4, 5, 6};
  std::array<uint8_t, 6> dst{};
  fill_from_frame(dst.data(), IDENTITY.data(), src, 2, 1, 2, 1, false, false);
  EXPECT_EQ(dst, (std::array<uint8_t, 6>{1, 2, 3, 4, 5, 6}));
  fill_from_frame(dst.data(), IDENTITY.data(), src, 2, 1, 2, 1, false, true);
  EXPECT_EQ(dst, (std::array<uint8_t, 6>{3, 2, 1, 6, 5, 4}));
}

TEST(ImageFill, WeighsTheChannelsForAGrayTensor) {
  const uint8_t src[6] = {255, 0, 0, 0, 255, 0};
  std::array<uint8_t, 2> dst{};
  fill_from_frame(dst.data(), IDENTITY.data(), src, 2, 1, 2, 1, true, false);
  EXPECT_EQ(dst, (std::array<uint8_t, 2>{77, 149}));
}

TEST(ImageFill, SamplesTheNearestSourcePixel) {
  // Every source pixel holds its own index in the red channel
  std::array<uint8_t, 7 * 5 * 3> src{};
  for (int i = 0; i < 7 * 5; i++)
    src[i * 3] = i;
  for (const int width : {3, 7, 10}) {
    std::array<uint8_t, 10 * 2 * 3> dst{};
    fill_from_frame(dst.data(), IDENTITY.data(), src.data(), 7, 5, width, 2, false, false);
    for (int y = 0; y < 2; y++) {
      for (int x = 0; x < width; x++)
        EXPECT_EQ(dst[(y * width + x) * 3], (y * 5 / 2) * 7 + x * 7 / width) << width << " " << x << " " << y;
    }
  }
}

}  // namespace esphome::image_fill::testing
