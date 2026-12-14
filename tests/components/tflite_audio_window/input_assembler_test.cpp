#include <gtest/gtest.h>

#include <array>
#include <vector>

#include "esphome/components/tflite_audio_window/input_assembler.h"

namespace esphome::tflite_audio_window::testing {

constexpr size_t SLICE_SIZE = 3;

/// A slice whose bytes all hold `value`, so the slice in each place of the input can be told apart.
std::array<int8_t, SLICE_SIZE> slice(int8_t value) {
  std::array<int8_t, SLICE_SIZE> result{};
  result.fill(value);
  return result;
}

/// The values of the slices a model input holds, in order.
std::vector<int> slices_of(const std::vector<int8_t> &input, size_t slices) {
  std::vector<int> values;
  for (size_t i = 0; i < slices; i++) {
    for (size_t j = 1; j < SLICE_SIZE; j++)
      EXPECT_EQ(input[i * SLICE_SIZE + j], input[i * SLICE_SIZE]) << "slice " << i << " is mixed";
    values.push_back(input[i * SLICE_SIZE]);
  }
  return values;
}

class InputAssemblerTest : public ::testing::Test {
 protected:
  void start(size_t slices, uint8_t interval) {
    this->slices = slices;
    ASSERT_TRUE(this->assembler.init(slices, SLICE_SIZE, interval));
    this->input.assign(slices * SLICE_SIZE, 0);
  }
  /// Add the slices from `first` to `last`; the values at which the model ran.
  std::vector<int> add(int first, int last) {
    std::vector<int> ran;
    for (int value = first; value <= last; value++) {
      if (this->assembler.add(this->input.data(), slice(static_cast<int8_t>(value)).data()))
        ran.push_back(value);
    }
    return ran;
  }
  InputAssembler assembler;
  std::vector<int8_t> input;
  size_t slices{0};
};

TEST_F(InputAssemblerTest, AStreamingModelRunsOncePerFullStrideWithTheSlicesInOrder) {
  this->start(3, 0);
  EXPECT_EQ(this->add(1, 2), std::vector<int>{});
  EXPECT_EQ(this->add(3, 3), std::vector<int>{3});
  EXPECT_EQ(slices_of(this->input, 3), (std::vector<int>{1, 2, 3}));
  EXPECT_EQ(this->add(4, 6), std::vector<int>{6});
  EXPECT_EQ(slices_of(this->input, 3), (std::vector<int>{4, 5, 6}));
}

TEST_F(InputAssemblerTest, ASlidingWindowWaitsUntilItIsFull) {
  this->start(4, 1);
  EXPECT_EQ(this->add(1, 3), std::vector<int>{});
  EXPECT_EQ(this->add(4, 4), std::vector<int>{4});
  EXPECT_EQ(slices_of(this->input, 4), (std::vector<int>{1, 2, 3, 4}));
}

TEST_F(InputAssemblerTest, AnIntervalShorterThanTheWindowRunsOnTheLatestSlices) {
  this->start(4, 2);
  EXPECT_EQ(this->add(1, 8), (std::vector<int>{4, 6, 8}));
  EXPECT_EQ(slices_of(this->input, 4), (std::vector<int>{5, 6, 7, 8}));
}

TEST_F(InputAssemblerTest, AnIntervalLongerThanTheWindowStillRunsOnTheLatestSlices) {
  this->start(3, 5);
  EXPECT_EQ(this->add(1, 4), std::vector<int>{});
  EXPECT_EQ(this->add(5, 5), std::vector<int>{5});
  EXPECT_EQ(slices_of(this->input, 3), (std::vector<int>{3, 4, 5}));
  EXPECT_EQ(this->add(6, 10), std::vector<int>{10});
  EXPECT_EQ(slices_of(this->input, 3), (std::vector<int>{8, 9, 10}));
}

TEST_F(InputAssemblerTest, AnInputThatTheInterpreterOverwritesDoesNotChangeTheNextRun) {
  this->start(3, 1);
  EXPECT_EQ(this->add(1, 3), std::vector<int>{3});
  std::fill(this->input.begin(), this->input.end(), static_cast<int8_t>(0x55));
  EXPECT_EQ(this->add(4, 4), std::vector<int>{4});
  EXPECT_EQ(slices_of(this->input, 3), (std::vector<int>{2, 3, 4}));
}

TEST_F(InputAssemblerTest, AReloadStartsTheWarmUpAgain) {
  this->start(3, 1);
  EXPECT_EQ(this->add(1, 2), std::vector<int>{});
  this->assembler.reset();
  EXPECT_EQ(this->add(3, 4), std::vector<int>{});
  EXPECT_EQ(this->add(5, 5), std::vector<int>{5});
  EXPECT_EQ(slices_of(this->input, 3), (std::vector<int>{3, 4, 5}));

  // A new session also begins at the first slice of the stride.
  this->start(3, 0);
  EXPECT_EQ(this->add(1, 1), std::vector<int>{});
  this->start(3, 0);
  EXPECT_EQ(this->add(1, 2), std::vector<int>{});
  EXPECT_EQ(this->add(3, 3), std::vector<int>{3});
}

TEST_F(InputAssemblerTest, TheWindowIsGivenBackAndTakenAgain) {
  this->start(3, 2);
  this->assembler.release();
  this->start(3, 2);
  EXPECT_EQ(this->add(1, 5), (std::vector<int>{3, 5}));
  EXPECT_EQ(slices_of(this->input, 3), (std::vector<int>{3, 4, 5}));
}

TEST(ClassProbabilityTest, AnInt8ProbabilityIsOffsetByItsZeroPoint) {
  const std::array<int8_t, 3> output{-128, 0, 127};
  EXPECT_EQ(class_probability(output.data(), 0), 0);
  EXPECT_EQ(class_probability(output.data(), 1), 128);
  EXPECT_EQ(class_probability(output.data(), 2), 255);
}

TEST(ClassProbabilityTest, OnlyTheSelectedClassIsRead) {
  const std::array<int8_t, 4> first{-128, 100, -128, -50};
  const std::array<int8_t, 4> second{127, -3, 127, -50};
  EXPECT_EQ(class_probability(first.data(), 3), class_probability(second.data(), 3));
  EXPECT_EQ(class_probability(first.data(), 3), 78);
  EXPECT_NE(class_probability(first.data(), 0), class_probability(second.data(), 0));

  const std::array<uint8_t, 3> unsigned_output{10, 200, 30};
  EXPECT_EQ(class_probability(unsigned_output.data(), 1), 200);
  EXPECT_EQ(class_probability(unsigned_output.data(), 2), 30);
}

TEST(ProbabilityQuantizationTest, OnlyA256thScaleAtTheTypesLowestValueCounts) {
  EXPECT_TRUE(is_probability_quantization(false, 1.0f / 256.0f, 0));
  EXPECT_TRUE(is_probability_quantization(true, 1.0f / 256.0f, -128));
  EXPECT_FALSE(is_probability_quantization(true, 1.0f / 256.0f, 0));
  EXPECT_FALSE(is_probability_quantization(false, 1.0f / 256.0f, -128));
  EXPECT_FALSE(is_probability_quantization(false, 1.0f / 255.0f, 0));
  EXPECT_FALSE(is_probability_quantization(false, 0.0f, 0));
}

}  // namespace esphome::tflite_audio_window::testing
