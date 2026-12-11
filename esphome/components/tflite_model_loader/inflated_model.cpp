#include "inflated_model.h"

#ifdef USE_TFLITE_MODEL_COMPRESSION
#include "esphome/core/log.h"
#include "miniz.h"  // the inflate decoder in the ESP32 ROM

namespace esphome::tflite_model_loader {

ESPHOME_LOG_TAG(TAG, "tflite_model_loader");

// TFLite Micro casts into the model, whose buffers are aligned to 16 bytes.
static constexpr size_t MODEL_ALIGNMENT = 16;

bool InflatedModel::inflate(const uint8_t *compressed, size_t compressed_size, size_t model_size) {
  this->reset();
  this->storage_ = RAMAllocator<uint8_t>().make_unique_array_for_overwrite(model_size + MODEL_ALIGNMENT - 1);
  if (!this->storage_) {
    ESP_LOGE(TAG, "Failed to allocate %zu bytes for the inflated model", model_size);
    return false;
  }
  // About 11 KB, too large for a task stack.
  auto state = RAMAllocator<tinfl_decompressor>().make_unique_array_for_overwrite(1);
  if (!state) {
    ESP_LOGE(TAG, "Failed to allocate %zu bytes for the decompressor", sizeof(tinfl_decompressor));
    this->reset();
    return false;
  }
  const auto address = reinterpret_cast<uintptr_t>(this->storage_.get());
  uint8_t *start = this->storage_.get() + (MODEL_ALIGNMENT - address % MODEL_ALIGNMENT) % MODEL_ALIGNMENT;

  tinfl_init(state.get());
  size_t consumed = compressed_size;
  size_t produced = model_size;
  const tinfl_status status = tinfl_decompress(state.get(), compressed, &consumed, start, start, &produced,
                                               TINFL_FLAG_PARSE_ZLIB_HEADER | TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
  if (status != TINFL_STATUS_DONE || produced != model_size) {
    ESP_LOGE(TAG, "Failed to inflate the model (status %d, %zu of %zu bytes)", static_cast<int>(status), produced,
             model_size);
    this->reset();
    return false;
  }
  this->data_ = start;
  return true;
}

}  // namespace esphome::tflite_model_loader

#endif  // USE_TFLITE_MODEL_COMPRESSION
