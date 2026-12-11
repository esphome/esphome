#include "tflite_ctc.h"

#ifdef USE_TFLITE_MICRO_HELPER

#include "esphome/core/log.h"

namespace esphome::tflite_ctc {

ESPHOME_LOG_TAG(TAG, "tflite_ctc");

bool CtcDecoder::decode(TfLiteTensor *const *outputs, size_t count) {
  this->id_count_ = 0;
  if (count != 1) {
    ESP_LOGE(TAG, "A CTC model needs 1 output, this one has %zu", count);
    return false;
  }
  if (outputs == nullptr || outputs[0] == nullptr || outputs[0]->dims == nullptr) {
    ESP_LOGE(TAG, "decode called without an output tensor");
    return false;
  }
  const TfLiteTensor *tensor = outputs[0];
  if (const char *error = ctc_shape_error(tensor->dims->data, tensor->dims->size, this->classes_, this->capacity_)) {
    ESP_LOGE(TAG, "The output tensor %s", error);
    return false;
  }
  if (tensor->type != kTfLiteFloat32 && tensor->type != kTfLiteInt8 && tensor->type != kTfLiteUInt8) {
    ESP_LOGE(TAG, "Unsupported output tensor type: %d", tensor->type);
    return false;
  }
  if (const char *error = ctc_data_error(tensor->data.raw, tensor->type != kTfLiteFloat32, tensor->params.scale)) {
    ESP_LOGE(TAG, "The output tensor %s", error);
    return false;
  }
  const size_t steps = tensor->dims->data[1];
  const size_t classes = this->classes_;
  bool read = true;
  const size_t id_count = ctc_greedy_decode(this->ids_, steps, classes, this->blank_, [tensor, &read](size_t index) {
    float value = 0.0f;
    if (!tflite_output_processor::read_tensor_value(tensor, index, &value))
      read = false;
    return value;
  });
  if (!read) {
    ESP_LOGE(TAG, "The output tensor is smaller than its shape");
    return false;
  }
  if (id_count == CTC_NAN_SCORE) {
    ESP_LOGE(TAG, "The output tensor holds NaN scores");
    return false;
  }
  this->id_count_ = id_count;
  return true;
}

size_t CtcDecoder::text(char *out, size_t size) const {
  const size_t count = this->labels_ == nullptr ? 0 : this->id_count_;
  return ctc_join_labels(out, size, this->ids_, count, this->labels_, this->blank_);
}

}  // namespace esphome::tflite_ctc

#endif  // USE_TFLITE_MICRO_HELPER
