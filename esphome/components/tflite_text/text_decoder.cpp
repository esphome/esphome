#include "text_decoder.h"

#ifdef USE_TFLITE_MICRO_HELPER

#include "esphome/core/log.h"
#include "tokenizer.h"

namespace esphome::tflite_text {

ESPHOME_LOG_TAG(TAG, "tflite_text");

bool TextDecoder::decode(TfLiteTensor *const *outputs, size_t count) {
  // A failure must not leave the previous inference's result to be read.
  this->position_ = false;
  this->start_ = this->end_ = this->class_id_ = -1;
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
  // The softmax of a single logit is always 1, whatever the model says.
  if (classes < 2) {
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
        !tflite_output_processor::read_tensor_value(tensor, 1, &end)) {
      ESP_LOGE(TAG, "The positions of a type %d output cannot be read", tensor->type);
      return false;
    }
    if (!to_span(start, end, this->sequence_length_, this->start_, this->end_)) {
      ESP_LOGE(TAG, "The model reported no usable span: start %.1f, end %.1f", start, end);
      return false;
    }
    this->position_ = true;
    return true;
  }
  // The tensor holds logits, so the winning entry is not a probability: softmax it.
  const tflite_output_processor::ProcessedOutput result = tflite_output_processor::process_output(
      tensor, tflite_output_processor::OutputProcessing::OUTPUT_PROCESSING_SOFTMAX, 1.0f, false);
  if (!result.valid) {
    ESP_LOGE(TAG, "The %d logits of a type %d output could not be classified", classes, tensor->type);
    return false;
  }
  this->class_id_ = static_cast<int>(result.value);
  this->confidence_ = result.confidence;
  return true;
}

}  // namespace esphome::tflite_text

#endif  // USE_TFLITE_MICRO_HELPER
