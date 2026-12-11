#include "text_decoder.h"

#ifdef USE_TFLITE_MICRO_HELPER

#include <cmath>
#include <cstdint>

#include "esphome/core/log.h"

namespace esphome::tflite_text {

ESPHOME_LOG_TAG(TAG, "tflite_text");

// A token position is a whole index into the sequence; NaN, fractions and out-of-sequence values are not.
static bool to_position(float value, int sequence_length, int *position) {
  if (!(value >= 0.0f && value < static_cast<float>(sequence_length)) || value != std::floor(value))
    return false;
  *position = static_cast<int>(value);
  return true;
}

bool TextDecoder::decode(TfLiteTensor *const *outputs, size_t count) {
  // A failed decode leaves no earlier result to be read.
  this->position_ = false;
  this->start_ = this->end_ = 0;
  this->class_id_ = -1;
  this->confidence_ = 0.0f;
  if (count != 1) {
    ESP_LOGE(TAG, "A text model needs 1 output, this one has %zu", count);
    return false;
  }
  TfLiteTensor *tensor = outputs[0];
  if (tensor->dims == nullptr || tensor->dims->size != 2 || tensor->dims->data[0] != 1) {
    ESP_LOGE(TAG, "The output tensor is not [1, C]");
    return false;
  }
  const int classes = tensor->dims->data[1];
  if (classes <= 0) {
    ESP_LOGE(TAG, "The output tensor has %d classes", classes);
    return false;
  }
  if (this->position_output_) {
    if (classes != 2) {
      ESP_LOGE(TAG, "A position output needs 2 entries, this one has %d", classes);
      return false;
    }
    float start;
    float end;
    if (!tflite_output_processor::read_tensor_value(tensor, 0, &start) ||
        !tflite_output_processor::read_tensor_value(tensor, 1, &end) ||
        !to_position(start, this->sequence_length_, &this->start_) ||
        !to_position(end, this->sequence_length_, &this->end_)) {
      ESP_LOGE(TAG, "The position output holds no usable token positions");
      this->start_ = this->end_ = 0;
      return false;
    }
    this->position_ = true;
    return true;
  }
  // The tensor holds logits, so the winning entry is not a probability: softmax it.
  const tflite_output_processor::ProcessedOutput result = tflite_output_processor::process_output(
      tensor, tflite_output_processor::OutputProcessing::OUTPUT_PROCESSING_SOFTMAX, 1.0f, false);
  // A NaN logit leaves the winning confidence outside (0, 1], which no softmax can produce.
  if (!result.valid || !(result.confidence > 0.0f && result.confidence <= 1.0f)) {
    ESP_LOGE(TAG, "The logits hold no usable class");
    return false;
  }
  this->class_id_ = static_cast<int>(result.value);
  this->confidence_ = result.confidence;
  return true;
}

}  // namespace esphome::tflite_text

#endif  // USE_TFLITE_MICRO_HELPER
