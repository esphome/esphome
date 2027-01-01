#ifdef USE_HOST
#include <gtest/gtest.h>

#include <cstdint>
#include <cstring>
#include <vector>

#ifndef USE_TFLITE_MODEL_COMPRESSION
#define USE_TFLITE_MODEL_COMPRESSION
#endif
// NOLINTNEXTLINE(bugprone-suspicious-include): exercise the production loader on the host.
#include "esphome/components/tflite_model_loader/inflated_model.cpp"

namespace esphome::tflite_model_loader::testing {

static std::vector<uint8_t> make_model(size_t size) {
  std::vector<uint8_t> model(size);
  for (size_t i = 0; i < size; i++)
    model[i] = static_cast<uint8_t>(i * 7);
  return model;
}

/// A zlib stream that holds the model in one stored block.
static std::vector<uint8_t> make_stream(const std::vector<uint8_t> &model) {
  const auto low = static_cast<uint8_t>(model.size());
  const auto high = static_cast<uint8_t>(model.size() >> 8);
  std::vector<uint8_t> stream{0x78, 0x01, 0x01, low, high, static_cast<uint8_t>(~low), static_cast<uint8_t>(~high)};
  stream.insert(stream.end(), model.begin(), model.end());
  return stream;
}

TEST(InflatedModelTest, InflatesAnAlignedCopy) {
  const auto bytes = make_model(1000);
  const auto stream = make_stream(bytes);
  InflatedModel model;
  ASSERT_TRUE(model.inflate(stream.data(), stream.size(), bytes.size()));
  ASSERT_NE(model.data(), nullptr);
  EXPECT_EQ(reinterpret_cast<uintptr_t>(model.data()) % 16, 0u);
  EXPECT_EQ(memcmp(model.data(), bytes.data(), bytes.size()), 0);
  model.reset();
  EXPECT_EQ(model.data(), nullptr);
}

TEST(InflatedModelTest, RejectsAStreamOfAnotherSize) {
  const auto stream = make_stream(make_model(100));
  InflatedModel model;
  EXPECT_FALSE(model.inflate(stream.data(), stream.size(), 99));
  EXPECT_EQ(model.data(), nullptr);
  EXPECT_FALSE(model.inflate(stream.data(), stream.size(), 101));
  EXPECT_EQ(model.data(), nullptr);
}

TEST(InflatedModelTest, FailsOnABrokenStreamAndDropsAnEarlierModel) {
  auto stream = make_stream(make_model(64));
  InflatedModel model;
  ASSERT_TRUE(model.inflate(stream.data(), stream.size(), 64));
  EXPECT_FALSE(model.inflate(stream.data(), stream.size() - 1, 64));
  EXPECT_EQ(model.data(), nullptr);
  stream[0] = 0;
  EXPECT_FALSE(model.inflate(stream.data(), stream.size(), 64));
  EXPECT_EQ(model.data(), nullptr);
}

}  // namespace esphome::tflite_model_loader::testing
#endif  // USE_HOST
