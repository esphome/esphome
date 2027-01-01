#include "input_detection.h"

#include <algorithm>
#include <cstdint>

#ifdef USE_TFLITE_MICRO_HELPER
#include "esphome/core/log.h"
#endif

namespace esphome::tflite_detection {

namespace {
float intersection_over_union(const Detection &a, const Detection &b) {
  const float y_min = std::max(a.y_min, b.y_min);
  const float x_min = std::max(a.x_min, b.x_min);
  const float y_max = std::min(a.y_max, b.y_max);
  const float x_max = std::min(a.x_max, b.x_max);
  const float intersection = std::max(0.0f, y_max - y_min) * std::max(0.0f, x_max - x_min);
  const float area_a = std::max(0.0f, a.y_max - a.y_min) * std::max(0.0f, a.x_max - a.x_min);
  const float area_b = std::max(0.0f, b.y_max - b.y_min) * std::max(0.0f, b.x_max - b.x_min);
  const float union_area = area_a + area_b - intersection;
  return union_area > 0.0f ? intersection / union_area : 0.0f;
}
}  // namespace

bool suppresses(const Detection &kept, const Detection &candidate, float iou_threshold) {
  return kept.class_id == candidate.class_id && intersection_over_union(kept, candidate) > iou_threshold;
}

#ifdef USE_TFLITE_MICRO_HELPER

namespace {
ESPHOME_LOG_TAG(TAG, "tflite_detection");
}  // namespace

using tflite_output_processor::read_tensor_value;
using tflite_output_processor::tensor_element_count;

bool DetectionDecoder::decode(TfLiteTensor *const *outputs, size_t count) {
  this->detection_count_ = 0;
  if (count != 4) {
    ESP_LOGE(TAG, "A detection model needs 4 outputs, this one has %zu", count);
    return false;
  }
  const TfLiteTensor *boxes = outputs[0];
  if (boxes->dims == nullptr || boxes->dims->size != 3 || boxes->dims->data[2] != 4) {
    ESP_LOGE(TAG, "The boxes tensor is not [1, N, 4]");
    return false;
  }
  float total = 0.0f;
  if (!read_tensor_value(outputs[3], 0, &total)) {
    ESP_LOGE(TAG, "The detection count tensor could not be read");
    return false;
  }
  const size_t candidates = static_cast<size_t>(boxes->dims->data[1]);
  // The count is a float: a NaN or negative one means no detections, and the cast
  // of an out-of-range float to size_t is undefined.
  size_t available = 0;
  if (total > 0.0f)
    available = total >= static_cast<float>(candidates) ? candidates : static_cast<size_t>(total);
  // Each per-box tensor must hold at least as many entries as the boxes it describes. A shorter one is a malformed
  // model, not an empty scene.
  if (tensor_element_count(outputs[1]) < available || tensor_element_count(outputs[2]) < available) {
    ESP_LOGE(TAG, "The classes or scores tensor holds fewer values than the %zu detections reported", available);
    return false;
  }
  bool readable = true;
  auto get = [&](size_t index, Detection &detection) {
    float class_id = 0.0f;
    if (!read_tensor_value(outputs[2], index, &detection.score) || !read_tensor_value(outputs[1], index, &class_id) ||
        !read_tensor_value(boxes, index * 4 + 0, &detection.y_min) ||
        !read_tensor_value(boxes, index * 4 + 1, &detection.x_min) ||
        !read_tensor_value(boxes, index * 4 + 2, &detection.y_max) ||
        !read_tensor_value(boxes, index * 4 + 3, &detection.x_max)) {
      readable = false;
      return false;
    }
    // Written this way round so a NaN score is skipped.
    if (!(detection.score >= this->score_threshold_))
      return false;
    // Casting a NaN or out-of-range id is undefined, and such a box is no detection.
    if (!(class_id >= 0.0f && class_id <= static_cast<float>(INT16_MAX)))
      return false;
    detection.class_id = static_cast<int>(class_id);
    return true;
  };
  const size_t selected =
      select_detections(this->detections_, this->max_detections_, this->iou_threshold_, available, get);
  if (!readable) {
    ESP_LOGE(TAG, "A detection could not be read from the output tensors");
    return false;
  }
  this->detection_count_ = selected;
  return true;
}

#endif  // USE_TFLITE_MICRO_HELPER

}  // namespace esphome::tflite_detection
