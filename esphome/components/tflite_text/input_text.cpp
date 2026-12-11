#include "input_text.h"

#ifdef USE_TFLITE_MICRO_HELPER

#include <algorithm>
#include <cstring>

#include "esphome/core/log.h"

namespace esphome::tflite_text {

ESPHOME_LOG_TAG(TAG, "tflite_text");

bool TextInputPipeline::fill_all(TfLiteTensor *const *inputs, size_t count, const uint8_t *src, size_t size) {
  if (count < 1 || count > 3) {
    ESP_LOGE(TAG, "A text model has 1 to 3 inputs, this one has %zu", count);
    return false;
  }
  for (size_t index = 0; index < count; index++) {
    if (inputs[index]->type != kTfLiteInt32 || inputs[index]->dims == nullptr || inputs[index]->dims->size != 2 ||
        inputs[index]->dims->data[0] != 1) {
      ESP_LOGE(TAG, "Input %zu is not a [1, length] int32 tensor", index);
      return false;
    }
  }
  const auto in_range = [count](int role) { return role < static_cast<int>(count); };
  if (this->tokens_ < 0 || !in_range(this->tokens_) || !in_range(this->mask_) || !in_range(this->segment_)) {
    ESP_LOGE(TAG, "The input roles (%d, %d, %d) do not fit %zu inputs", this->tokens_, this->mask_, this->segment_,
             count);
    return false;
  }
  TfLiteTensor *const tokens = inputs[this->tokens_];
  if (size > static_cast<size_t>(tokens->bytes)) {
    ESP_LOGE(TAG, "%zu bytes of tokens do not fit the %zu-byte input", size, static_cast<size_t>(tokens->bytes));
    return false;
  }
  if (size % sizeof(int32_t) != 0) {
    ESP_LOGE(TAG, "%zu bytes are not a whole number of int32 token ids", size);
    return false;
  }
  // Clear first, so a shorter request cannot reuse the previous call's tail.
  memset(tokens->data.i32, 0, tokens->bytes);
  memcpy(tokens->data.i32, src, size);
  if (this->mask_ >= 0) {
    // The model must not attend to the padding.
    TfLiteTensor *const mask = inputs[this->mask_];
    const size_t mask_length = mask->bytes / sizeof(int32_t);
    const size_t attended = std::min(size / sizeof(int32_t), mask_length);
    std::fill_n(mask->data.i32, attended, 1);
    std::fill_n(mask->data.i32 + attended, mask_length - attended, 0);
  }
  if (this->segment_ >= 0)
    std::fill_n(inputs[this->segment_]->data.i32, inputs[this->segment_]->bytes / sizeof(int32_t), 0);
  return true;
}

}  // namespace esphome::tflite_text

#endif  // USE_TFLITE_MICRO_HELPER
