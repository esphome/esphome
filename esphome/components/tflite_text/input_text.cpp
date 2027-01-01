#include "input_text.h"

#ifdef USE_TFLITE_MICRO_HELPER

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
    if (inputs[index]->bytes != inputs[0]->bytes) {
      ESP_LOGE(TAG, "Input %zu does not have the length of the token input", index);
      return false;
    }
  }
  const size_t length = inputs[0]->bytes / sizeof(int32_t);
  const TextFill result =
      fill_text_inputs(this->tokenizer_, src, size, inputs[0]->data.i32, count > 1 ? inputs[1]->data.i32 : nullptr,
                       count > 2 ? inputs[2]->data.i32 : nullptr, length);
  switch (result) {
    case TextFill::TEXT_FILL_OK:
      return true;
    case TextFill::TEXT_FILL_TRUNCATED:
      ESP_LOGW(TAG, "The text was cut to fit the %zu-token input", length);
      return true;
    case TextFill::TEXT_FILL_NO_ROOM:
      ESP_LOGE(TAG, "A %zu-token input is too short for the start and end tokens", length);
      break;
    case TextFill::TEXT_FILL_EMPTY:
      ESP_LOGE(TAG, "There is nothing to run: the %s is empty", this->tokenizer_ != nullptr ? "text" : "token list");
      break;
    case TextFill::TEXT_FILL_BAD_ID:
      ESP_LOGE(TAG, "The token ids hold a negative id");
      break;
    case TextFill::TEXT_FILL_NOT_FITTED:
      ESP_LOGE(TAG, "%zu bytes are not a whole number of int32 token ids that fits the %zu-token input", size, length);
      break;
  }
  return false;
}

}  // namespace esphome::tflite_text

#endif  // USE_TFLITE_MICRO_HELPER
