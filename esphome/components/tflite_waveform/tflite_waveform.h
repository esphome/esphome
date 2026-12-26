#pragma once

#include "esphome/core/defines.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

#ifdef USE_TFLITE_MICRO_HELPER
#include "esphome/components/tflite_micro_runtime/tflite_micro_runtime.h"
#include "esphome/components/tflite_output_processor/output_processor.h"
#endif

namespace esphome::tflite_waveform {

/// Full scale of a 16-bit sample, which a model sees as 1.0.
static constexpr float PCM_FULL_SCALE = 32768.0f;

/// A 16-bit sample as the model's input, in [-1.0, 1.0).
inline float pcm_to_float(int16_t sample) { return static_cast<float>(sample) / PCM_FULL_SCALE; }

/// A model output as a 16-bit sample, saturated; NaN becomes silence.
inline int16_t float_to_pcm(float value) {
  const float scaled = value * PCM_FULL_SCALE;
  if (std::isnan(scaled))
    return 0;
  if (scaled >= 32767.0f)
    return 32767;
  if (scaled <= -32768.0f)
    return -32768;
  return static_cast<int16_t>(std::lroundf(scaled));
}

/// Quantize a value to [low, high] with the tensor's scale (which must not be 0) and zero point.
inline int quantize(float value, float scale, int zero_point, int low, int high) {
  // Rounded before the zero point is added, as TensorFlow Lite quantizes.
  const float scaled = value / scale;
  if (scaled >= static_cast<float>(high - zero_point))
    return high;
  if (scaled <= static_cast<float>(low - zero_point))
    return low;
  return static_cast<int>(std::lroundf(scaled)) + zero_point;
}

/// Element type of a tensor that holds a waveform.
enum class SampleType : uint8_t {
  SAMPLE_TYPE_FLOAT32,
  SAMPLE_TYPE_INT8,
  SAMPLE_TYPE_UINT8,
};

/// The data of a tensor that holds a waveform. The scale and zero point apply to the quantized types.
struct SampleTensor {
  SampleType type;
  void *data;
  size_t bytes;
  float scale;
  int zero_point;

  size_t samples() const {
    return this->type == SampleType::SAMPLE_TYPE_FLOAT32 ? this->bytes / sizeof(float) : this->bytes;
  }
  /// False for a quantized tensor whose scale is not a positive number, which would turn audio into silence or noise.
  bool has_scale() const {
    return this->type == SampleType::SAMPLE_TYPE_FLOAT32 || (std::isfinite(this->scale) && this->scale > 0.0f);
  }
};

/// Write one frame of 16-bit samples into @p tensor.
/// @param src  tensor.samples() samples, which need not be aligned.
inline void write_samples(const SampleTensor &tensor, const uint8_t *src) {
  const size_t samples = tensor.samples();
  for (size_t i = 0; i < samples; i++) {
    int16_t sample;
    memcpy(&sample, src + i * sizeof(int16_t), sizeof(int16_t));
    const float value = pcm_to_float(sample);
    switch (tensor.type) {
      case SampleType::SAMPLE_TYPE_FLOAT32:
        static_cast<float *>(tensor.data)[i] = value;
        break;
      case SampleType::SAMPLE_TYPE_INT8:
        static_cast<int8_t *>(tensor.data)[i] =
            static_cast<int8_t>(quantize(value, tensor.scale, tensor.zero_point, -128, 127));
        break;
      case SampleType::SAMPLE_TYPE_UINT8:
        static_cast<uint8_t *>(tensor.data)[i] =
            static_cast<uint8_t>(quantize(value, tensor.scale, tensor.zero_point, 0, 255));
        break;
    }
  }
}

/// Read @p tensor as 16-bit samples.
/// @param out  Room for tensor.samples() samples.
inline void read_samples(const SampleTensor &tensor, int16_t *out) {
  const size_t samples = tensor.samples();
  for (size_t i = 0; i < samples; i++) {
    float value = 0.0f;
    switch (tensor.type) {
      case SampleType::SAMPLE_TYPE_FLOAT32:
        value = static_cast<const float *>(tensor.data)[i];
        break;
      case SampleType::SAMPLE_TYPE_INT8:
        value = (static_cast<const int8_t *>(tensor.data)[i] - tensor.zero_point) * tensor.scale;
        break;
      case SampleType::SAMPLE_TYPE_UINT8:
        value = (static_cast<const uint8_t *>(tensor.data)[i] - tensor.zero_point) * tensor.scale;
        break;
    }
    out[i] = float_to_pcm(value);
  }
}

/// Whether a frame of @p size bytes can be written into @p tensor.
inline bool accepts_frame(const SampleTensor &tensor, size_t size) {
  return tensor.data != nullptr && tensor.has_scale() && size == tensor.samples() * sizeof(int16_t);
}

/// Whether @p tensor can be read into a buffer of @p capacity samples.
inline bool fits_buffer(const SampleTensor &tensor, size_t capacity) {
  const size_t samples = tensor.samples();
  return tensor.data != nullptr && tensor.has_scale() && samples != 0 && samples <= capacity;
}

#ifdef USE_TFLITE_MICRO_HELPER
/// @brief Fills the model's input from one frame of 16-bit PCM samples.
class WaveformInputPipeline final : public tflite_micro_runtime::InputPipeline {
 public:
  /// @param size  Bytes in @p src, two per sample of the input tensor.
  bool fill(TfLiteTensor *input, const uint8_t *src, size_t size) override;
  const char *name() const override { return "waveform"; }
};

/// @brief Turns the model's single output into one frame of 16-bit PCM samples.
class WaveformDecoder final : public tflite_output_processor::OutputDecoder {
 public:
  /// @param samples  Storage for @p capacity samples, from code generation.
  WaveformDecoder(int16_t *samples, size_t capacity) : samples_(samples), capacity_(capacity) {}

  bool decode(TfLiteTensor *const *outputs, size_t count) override;

  const int16_t *samples() const { return this->samples_; }
  size_t sample_count() const { return this->count_; }

 protected:
  int16_t *samples_;
  size_t capacity_;
  size_t count_{0};
};
#endif

}  // namespace esphome::tflite_waveform
