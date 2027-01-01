#include "tflite_waveform.h"

#ifdef USE_TFLITE_MICRO_HELPER

#include "esphome/core/log.h"

namespace esphome::tflite_waveform {

ESPHOME_LOG_TAG(TAG, "tflite_waveform");

/// @return false for a tensor type that cannot hold a waveform.
static bool to_sample_tensor(const TfLiteTensor *tensor, SampleTensor &samples) {
  switch (tensor->type) {
    case kTfLiteFloat32:
      samples.type = SampleType::SAMPLE_TYPE_FLOAT32;
      break;
    case kTfLiteInt8:
      samples.type = SampleType::SAMPLE_TYPE_INT8;
      break;
    case kTfLiteUInt8:
      samples.type = SampleType::SAMPLE_TYPE_UINT8;
      break;
    default:
      return false;
  }
  samples.data = tensor->data.raw;
  samples.bytes = tensor->bytes;
  samples.scale = tensor->params.scale;
  samples.zero_point = tensor->params.zero_point;
  return true;
}

bool WaveformInputPipeline::fill(TfLiteTensor *input, const uint8_t *src, size_t size) {
  if (input == nullptr || input->data.raw == nullptr || src == nullptr) {
    ESP_LOGE(TAG, "fill called without a tensor or samples");
    return false;
  }
  SampleTensor tensor;
  if (!to_sample_tensor(input, tensor)) {
    ESP_LOGE(TAG, "Unsupported input tensor type: %d", input->type);
    return false;
  }
  if (!tensor.has_scale()) {
    ESP_LOGE(TAG, "The quantized input tensor has no usable scale");
    return false;
  }
  if (!accepts_frame(tensor, size)) {
    ESP_LOGE(TAG, "The frame is %zu bytes, the model wants %zu", size, tensor.samples() * sizeof(int16_t));
    return false;
  }
  write_samples(tensor, src);
  return true;
}

bool WaveformDecoder::decode(TfLiteTensor *const *outputs, size_t count) {
  this->count_ = 0;
  if (count != 1) {
    ESP_LOGE(TAG, "A waveform model needs 1 output, this one has %zu", count);
    return false;
  }
  if (outputs == nullptr || outputs[0] == nullptr || outputs[0]->data.raw == nullptr) {
    ESP_LOGE(TAG, "decode called without an output tensor");
    return false;
  }
  SampleTensor tensor;
  if (!to_sample_tensor(outputs[0], tensor)) {
    ESP_LOGE(TAG, "Unsupported output tensor type: %d", outputs[0]->type);
    return false;
  }
  if (!tensor.has_scale()) {
    ESP_LOGE(TAG, "The quantized output tensor has no usable scale");
    return false;
  }
  if (!fits_buffer(tensor, this->capacity_)) {
    ESP_LOGE(TAG, "The output has %zu samples, the buffer holds %zu", tensor.samples(), this->capacity_);
    return false;
  }
  read_samples(tensor, this->samples_);
  this->count_ = tensor.samples();
  return true;
}

}  // namespace esphome::tflite_waveform

#endif  // USE_TFLITE_MICRO_HELPER
