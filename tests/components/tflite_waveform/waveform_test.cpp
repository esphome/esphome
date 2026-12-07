#include <gtest/gtest.h>

#include <cstring>
#include <limits>

#include "esphome/components/tflite_waveform/tflite_waveform.h"

namespace esphome::tflite_waveform::testing {

TEST(WaveformTest, FullScaleMapsToPlusMinusOne) {
  EXPECT_FLOAT_EQ(pcm_to_float(-32768), -1.0f);
  EXPECT_FLOAT_EQ(pcm_to_float(0), 0.0f);
  EXPECT_FLOAT_EQ(pcm_to_float(16384), 0.5f);
}

TEST(WaveformTest, EverySampleSurvivesARoundTrip) {
  for (int sample = -32768; sample <= 32767; sample++)
    ASSERT_EQ(float_to_pcm(pcm_to_float(static_cast<int16_t>(sample))), sample);
}

TEST(WaveformTest, OutputsBeyondFullScaleSaturate) {
  EXPECT_EQ(float_to_pcm(1.0f), 32767);
  EXPECT_EQ(float_to_pcm(8.0f), 32767);
  EXPECT_EQ(float_to_pcm(-8.0f), -32768);
  EXPECT_EQ(float_to_pcm(std::numeric_limits<float>::infinity()), 32767);
  EXPECT_EQ(float_to_pcm(std::numeric_limits<float>::quiet_NaN()), 0);
}

TEST(WaveformTest, QuantizationAppliesTheZeroPointAndClamps) {
  EXPECT_EQ(quantize(0.5f, 1.0f / 128.0f, 0, -128, 127), 64);
  EXPECT_EQ(quantize(0.0f, 1.0f / 128.0f, 128, 0, 255), 128);
  EXPECT_EQ(quantize(1.0f, 1.0f / 128.0f, 0, -128, 127), 127);
  EXPECT_EQ(quantize(-2.0f, 1.0f / 128.0f, 0, -128, 127), -128);
}

TEST(WaveformTest, HalfStepsRoundBeforeTheZeroPoint) {
  const float scale = 1.0f / 128.0f;
  const float half_step = pcm_to_float(-128);  // half a quantization step below zero
  EXPECT_EQ(quantize(half_step, scale, 0, -128, 127), -1);
  EXPECT_EQ(quantize(half_step, scale, 128, 0, 255), 127);
}

template<typename T, size_t N> SampleTensor tensor_of(SampleType type, T (&data)[N], float scale, int zero_point) {
  return {type, data, sizeof(data), scale, zero_point};
}

TEST(WaveformTest, AFrameMustMatchTheTensorByteForByte) {
  float data[4];
  const SampleTensor tensor = tensor_of(SampleType::SAMPLE_TYPE_FLOAT32, data, 0.0f, 0);
  EXPECT_TRUE(accepts_frame(tensor, 8));
  EXPECT_FALSE(accepts_frame(tensor, 6));
  EXPECT_FALSE(accepts_frame(tensor, 10));
}

TEST(WaveformTest, AnUnalignedFrameFillsEveryTensorType) {
  const int16_t samples[3]{0, 16384, -32768};
  alignas(int16_t) uint8_t bytes[sizeof(samples) + 1];
  memcpy(bytes + 1, samples, sizeof(samples));

  float floats[3];
  write_samples(tensor_of(SampleType::SAMPLE_TYPE_FLOAT32, floats, 0.0f, 0), bytes + 1);
  EXPECT_FLOAT_EQ(floats[1], 0.5f);
  EXPECT_FLOAT_EQ(floats[2], -1.0f);

  int8_t signed_bytes[3];
  write_samples(tensor_of(SampleType::SAMPLE_TYPE_INT8, signed_bytes, 1.0f / 128.0f, 0), bytes + 1);
  EXPECT_EQ(signed_bytes[0], 0);
  EXPECT_EQ(signed_bytes[1], 64);
  EXPECT_EQ(signed_bytes[2], -128);

  uint8_t unsigned_bytes[3];
  write_samples(tensor_of(SampleType::SAMPLE_TYPE_UINT8, unsigned_bytes, 1.0f / 128.0f, 128), bytes + 1);
  EXPECT_EQ(unsigned_bytes[0], 128);
  EXPECT_EQ(unsigned_bytes[1], 192);
  EXPECT_EQ(unsigned_bytes[2], 0);
}

TEST(WaveformTest, AnOutputIsDequantizedIntoSamples) {
  int16_t out[2];
  float floats[2]{0.5f, -1.0f};
  read_samples(tensor_of(SampleType::SAMPLE_TYPE_FLOAT32, floats, 0.0f, 0), out);
  EXPECT_EQ(out[0], 16384);
  EXPECT_EQ(out[1], -32768);

  int8_t signed_bytes[2]{74, -54};
  read_samples(tensor_of(SampleType::SAMPLE_TYPE_INT8, signed_bytes, 1.0f / 128.0f, 10), out);
  EXPECT_EQ(out[0], 16384);
  EXPECT_EQ(out[1], -16384);

  uint8_t unsigned_bytes[2]{192, 64};
  read_samples(tensor_of(SampleType::SAMPLE_TYPE_UINT8, unsigned_bytes, 1.0f / 128.0f, 128), out);
  EXPECT_EQ(out[0], 16384);
  EXPECT_EQ(out[1], -16384);
}

TEST(WaveformTest, AQuantizedTensorWithoutAScaleIsRejected) {
  int8_t data[2]{};
  const SampleTensor tensor = tensor_of(SampleType::SAMPLE_TYPE_INT8, data, 0.0f, 0);
  EXPECT_FALSE(accepts_frame(tensor, 4));
  EXPECT_FALSE(fits_buffer(tensor, 2));
}

TEST(WaveformTest, AnOutputMustFitTheBuffer) {
  float data[4];
  const SampleTensor tensor = tensor_of(SampleType::SAMPLE_TYPE_FLOAT32, data, 0.0f, 0);
  EXPECT_TRUE(fits_buffer(tensor, 4));
  EXPECT_FALSE(fits_buffer(tensor, 3));
  EXPECT_FALSE(fits_buffer({SampleType::SAMPLE_TYPE_FLOAT32, data, 0, 0.0f, 0}, 4));
}

TEST(WaveformTest, AQuantizedTensorNeedsAFinitePositiveScale) {
  int8_t data[2] = {};
  EXPECT_TRUE(accepts_frame(tensor_of(SampleType::SAMPLE_TYPE_INT8, data, 0.5f, 0), 4));
  for (const float scale : {0.0f, -0.5f, NAN, INFINITY}) {
    const SampleTensor tensor = tensor_of(SampleType::SAMPLE_TYPE_INT8, data, scale, 0);
    EXPECT_FALSE(accepts_frame(tensor, 4)) << scale;
    EXPECT_FALSE(fits_buffer(tensor, 2)) << scale;
  }
}

}  // namespace esphome::tflite_waveform::testing
