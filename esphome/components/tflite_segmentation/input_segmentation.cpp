#include "input_segmentation.h"

#ifdef USE_TFLITE_MICRO_HELPER

#include <cmath>

#include "esphome/core/log.h"

namespace esphome::tflite_segmentation {

ESPHOME_LOG_TAG(TAG, "tflite_segmentation");

bool SegmentationDecoder::decode(TfLiteTensor *const *outputs, size_t count) {
  // A failed decode leaves no size behind, so an earlier or half written label image is not read.
  this->width_ = 0;
  this->height_ = 0;
  this->classes_ = 0;
  if (count != 1) {
    ESP_LOGE(TAG, "A segmentation model needs 1 output, this one has %zu", count);
    return false;
  }
  TfLiteTensor *mask = outputs[0];
  if (mask->dims == nullptr || mask->dims->size != 4 || mask->dims->data[0] != 1) {
    ESP_LOGE(TAG, "The mask tensor is not [1, height, width, classes]");
    return false;
  }
  const size_t height = mask->dims->data[1];
  const size_t width = mask->dims->data[2];
  const size_t classes = mask->dims->data[3];
  if (height == 0 || width == 0 || classes == 0 || classes > 256) {
    ESP_LOGE(TAG, "Unusable mask %zux%zu with %zu classes", width, height, classes);
    return false;
  }
  const size_t pixels = width * height;
  if (this->labels_ == nullptr) {
    ESP_LOGE(TAG, "The %zu-byte label image could not be allocated at boot", this->capacity_);
    return false;
  }
  if (pixels > this->capacity_) {
    ESP_LOGE(TAG, "The mask has %zu pixels, the label image holds %zu", pixels, this->capacity_);
    return false;
  }
  for (size_t pixel = 0; pixel < pixels; pixel++) {
    float best = -INFINITY;
    size_t best_class = 0;
    for (size_t class_index = 0; class_index < classes; class_index++) {
      float value;
      if (!tflite_output_processor::read_tensor_value(mask, pixel * classes + class_index, &value)) {
        ESP_LOGE(TAG, "The mask tensor could not be read");
        return false;
      }
      if (value > best) {
        best = value;
        best_class = class_index;
      }
    }
    this->labels_[pixel] = static_cast<uint8_t>(best_class);
  }
  this->width_ = width;
  this->height_ = height;
  this->classes_ = classes;
  return true;
}

}  // namespace esphome::tflite_segmentation

#endif  // USE_TFLITE_MICRO_HELPER
