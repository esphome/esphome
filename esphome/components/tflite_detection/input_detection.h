#pragma once

#include "esphome/core/defines.h"

#include <cstddef>
#include <cstdint>
#include <limits>

#ifdef USE_TFLITE_MICRO_HELPER
#include "esphome/components/tflite_output_processor/output_processor.h"
#endif

namespace esphome::tflite_detection {

/// @brief One decoded box, in the model's normalized coordinates.
struct Detection {
  float y_min{0.0f};
  float x_min{0.0f};
  float y_max{0.0f};
  float x_max{0.0f};
  int class_id{0};
  float score{0.0f};
};

/// The layout of the model's output.
enum class DetectionFormat : uint8_t {
  DETECTION_FORMAT_SSD,     // boxes, classes, scores and count, after the model's own post-processing
  DETECTION_FORMAT_YOLOV5,  // [1, candidates, 5 + classes]: center x, center y, width, height, objectness
  DETECTION_FORMAT_YOLOV8,  // [1, 4 + classes, candidates]: center x, center y, width, height
};

/// @brief Reads one raw YOLO candidate; false when its score is below the threshold.
///
/// The score is the best class score, multiplied by the objectness when the model has
/// one. Coordinates are normalized to the input frame, as TensorFlow Lite exports
/// report them, and the box is converted from center and size to its corners.
///
/// @param value  `value(field)` returns field @p field of this candidate.
template<typename Value>
bool yolo_candidate(Value &&value, size_t classes, bool has_objectness, float score_threshold, Detection &detection) {
  const float objectness = has_objectness ? value(4) : 1.0f;
  // Class scores are at most 1, so a low objectness settles it without reading them. Written to skip NaN.
  if (has_objectness && !(objectness >= score_threshold))
    return false;
  const size_t first_class = has_objectness ? 5 : 4;
  size_t best = 0;
  // Not the first class score, so that a NaN there cannot hide the others: no comparison with NaN holds.
  float best_score = -std::numeric_limits<float>::infinity();
  for (size_t index = 0; index < classes; index++) {
    const float score = value(first_class + index);
    if (score > best_score) {
      best = index;
      best_score = score;
    }
  }
  detection.score = objectness * best_score;
  if (!(detection.score >= score_threshold))
    return false;
  const float center_x = value(0);
  const float center_y = value(1);
  const float half_width = value(2) * 0.5f;
  const float half_height = value(3) * 0.5f;
  detection.x_min = center_x - half_width;
  detection.x_max = center_x + half_width;
  detection.y_min = center_y - half_height;
  detection.y_max = center_y + half_height;
  detection.class_id = static_cast<int>(best);
  return true;
}

/// @brief Adds @p candidate to @p pool, which holds the best @p count candidates in descending score order.
///
/// A full pool drops its worst entry, or the candidate when it is no better.
/// @return the new number of candidates in the pool, at most @p capacity.
inline size_t keep_best(Detection *pool, size_t count, size_t capacity, const Detection &candidate) {
  if (capacity == 0)
    return 0;
  size_t slot;
  if (count < capacity) {
    slot = count++;
  } else if (candidate.score > pool[count - 1].score) {
    slot = count - 1;
  } else {
    return count;
  }
  while (slot > 0 && pool[slot - 1].score < candidate.score) {
    pool[slot] = pool[slot - 1];
    slot--;
  }
  pool[slot] = candidate;
  return count;
}

/// Whether a kept box of the same class overlaps `candidate` by more than `iou_threshold`.
bool suppresses(const Detection &kept, const Detection &candidate, float iou_threshold);

/// @brief keep_best() for raw candidates: a full pool first drops the boxes that suppression drops.
///
/// One object yields many overlapping candidates. Without this they can fill the pool and push out
/// a lower-scoring object before suppression sees it. Nothing is dropped while there is room. Once
/// the pool has filled, this approximates suppression over all candidates: a box can be dropped for
/// one that a later, better candidate suppresses.
/// @param distinct  False at first, then kept by the caller for this pool: true while the full pool is
///                  known to hold no overlaps, so the comparison of every box is not repeated.
/// @return the new number of candidates in the pool, at most @p capacity.
inline size_t keep_distinct(Detection *pool, size_t count, size_t capacity, float iou_threshold,
                            const Detection &candidate, bool &distinct) {
  if (count == capacity && !distinct) {
    // The pool is in descending score order, so only a box that is itself kept suppresses another.
    size_t kept = 0;
    for (size_t i = 0; i < count; i++) {
      bool covered = false;
      for (size_t j = 0; j < kept && !covered; j++)
        covered = suppresses(pool[j], pool[i], iou_threshold);
      if (!covered)
        pool[kept++] = pool[i];
    }
    distinct = kept == count;
    count = kept;
  }
  // A box that enters the pool can overlap one already there.
  if (count < capacity || (count != 0 && candidate.score > pool[count - 1].score))
    distinct = false;
  return keep_best(pool, count, capacity, candidate);
}

/// @brief Greedy non-maximum suppression in descending score order, then the cap.
///
/// `get(index, detection)` fills candidate `index` and returns false to skip it. Each
/// pass picks the best candidate after the previous pick that no kept box suppresses,
/// so only a box that is itself kept suppresses another, and no buffer for all the
/// candidates is needed.
///
/// @return the number of boxes written to `selected`, at most `max_detections`.
template<typename Get>
size_t select_detections(Detection *selected, size_t max_detections, float iou_threshold, size_t candidates,
                         Get &&get) {
  size_t count = 0;
  float last_score = 0.0f;
  size_t last_index = 0;
  while (count < max_detections) {
    bool found = false;
    Detection best;
    size_t best_index = 0;
    for (size_t index = 0; index < candidates; index++) {
      Detection candidate;
      if (!get(index, candidate))
        continue;
      // Candidates ordered before the previous pick were kept or suppressed already.
      if (count > 0 && !(candidate.score < last_score || (candidate.score == last_score && index > last_index)))
        continue;
      if (found && candidate.score <= best.score)
        continue;
      bool covered = false;
      for (size_t i = 0; i < count && !covered; i++)
        covered = suppresses(selected[i], candidate, iou_threshold);
      if (covered)
        continue;
      best = candidate;
      best_index = index;
      found = true;
    }
    if (!found)
      break;
    selected[count++] = best;
    last_score = best.score;
    last_index = best_index;
  }
  return count;
}

/// @brief Decodes the single output of a YOLO model, in either layout, into @p selected.
///
/// yolov5 stores one candidate per row, yolov8 one per column. Every candidate is scored once, and
/// the best @p pool_capacity are kept in @p pool, which keep_distinct() clears of overlaps when it
/// fills; suppression then runs over that pool only, so its cost does not grow with the thousands of
/// candidates a YOLO output holds.
///
/// @param pool   Scratch storage for @p pool_capacity candidates, a few times `max_detections`.
/// @param value  `value(index)` returns the dequantized tensor element at @p index.
/// @return the number of boxes written, at most `max_detections`.
template<typename Value>
size_t decode_yolo(Detection *selected, size_t max_detections, Detection *pool, size_t pool_capacity,
                   float score_threshold, float iou_threshold, DetectionFormat format, size_t fields, size_t candidates,
                   Value &&value) {
  const bool v5 = format == DetectionFormat::DETECTION_FORMAT_YOLOV5;
  const size_t classes = fields - (v5 ? 5 : 4);
  size_t pooled = 0;
  bool distinct = false;
  for (size_t index = 0; index < candidates; index++) {
    auto field_value = [&](size_t field) { return value(v5 ? index * fields + field : field * candidates + index); };
    Detection detection;
    if (yolo_candidate(field_value, classes, v5, score_threshold, detection))
      pooled = keep_distinct(pool, pooled, pool_capacity, iou_threshold, detection, distinct);
  }
  return select_detections(selected, max_detections, iou_threshold, pooled, [pool](size_t index, Detection &detection) {
    detection = pool[index];
    return true;
  });
}

// The readers below are templates over the tensor type, so host tests can run them on a double.

/// The values TfLiteTensor::type takes for the element types the decoder reads.
struct TensorTypeCodes {
  int float32;
  int uint8;
  int int8;
  int int32;
};

/// Number of entries a tensor can hold; 0 for a tensor without usable dimensions.
template<typename Tensor> size_t tensor_elements(const Tensor *tensor) {
  if (tensor == nullptr || tensor->dims == nullptr)
    return 0;
  size_t count = 1;
  for (int i = 0; i < tensor->dims->size; i++) {
    if (tensor->dims->data[i] <= 0)
      return 0;
    count *= static_cast<size_t>(tensor->dims->data[i]);
  }
  return count;
}

/// One dequantized entry of a tensor whose bounds the caller checked; false for another element type.
template<typename Tensor>
bool dequantize_element(const Tensor *tensor, size_t index, float *out, const TensorTypeCodes &types) {
  const int type = static_cast<int>(tensor->type);
  if (type == types.float32) {
    *out = tensor->data.f[index];
  } else if (type == types.uint8) {
    *out = (static_cast<int>(tensor->data.uint8[index]) - tensor->params.zero_point) * tensor->params.scale;
  } else if (type == types.int8) {
    *out = (static_cast<int>(tensor->data.int8[index]) - tensor->params.zero_point) * tensor->params.scale;
  } else if (type == types.int32) {
    *out = static_cast<float>(tensor->data.i32[index]);
  } else {
    return false;
  }
  return true;
}

/// One dequantized entry of an output tensor; false past its end or for another element type.
template<typename Tensor>
bool read_element(const Tensor *tensor, size_t index, float *out, const TensorTypeCodes &types) {
  if (tensor == nullptr || tensor->data.raw == nullptr || index >= tensor_elements(tensor))
    return false;
  return dequantize_element(tensor, index, out, types);
}

/// @brief decode_yolo() on the model's output tensor.
///
/// @param count  Receives the number of boxes written to @p selected.
/// @return false when the tensor is not a [1, N, M] matrix with class scores of a readable type.
template<typename Tensor>
bool decode_yolo_tensor(const Tensor *tensor, const TensorTypeCodes &types, DetectionFormat format,
                        float score_threshold, float iou_threshold, Detection *selected, size_t max_detections,
                        Detection *pool, size_t pool_capacity, size_t &count) {
  count = 0;
  if (tensor == nullptr || tensor->dims == nullptr || tensor->dims->size != 3 || tensor->dims->data[0] != 1 ||
      tensor->dims->data[1] <= 0 || tensor->dims->data[2] <= 0)
    return false;
  const bool v5 = format == DetectionFormat::DETECTION_FORMAT_YOLOV5;
  const size_t fields = tensor->dims->data[v5 ? 2 : 1];
  const size_t candidates = tensor->dims->data[v5 ? 1 : 2];
  float probe = 0.0f;
  if (fields <= (v5 ? 5u : 4u) || !read_element(tensor, 0, &probe, types))
    return false;
  count = decode_yolo(selected, max_detections, pool, pool_capacity, score_threshold, iou_threshold, format, fields,
                      candidates, [tensor, &types](size_t index) {
                        // The shape, so every index, and the type were checked above.
                        float out = 0.0f;
                        dequantize_element(tensor, index, &out, types);
                        return out;
                      });
  return true;
}

#ifdef USE_TFLITE_MICRO_HELPER
/// @brief Decodes a detection model's outputs: the four of SSD post-processing, or raw YOLO candidates.
class DetectionDecoder final : public tflite_output_processor::OutputDecoder {
 public:
  /// @param detections  Storage for @p max_detections boxes, from code generation.
  /// @param pool  Storage for @p pool_capacity YOLO candidates, from code generation; unused for SSD.
  DetectionDecoder(float score_threshold, Detection *detections, size_t max_detections, float iou_threshold,
                   DetectionFormat format = DetectionFormat::DETECTION_FORMAT_SSD, Detection *pool = nullptr,
                   size_t pool_capacity = 0)
      : score_threshold_(score_threshold),
        max_detections_(max_detections),
        iou_threshold_(iou_threshold),
        detections_(detections),
        pool_(pool),
        pool_capacity_(pool_capacity),
        format_(format) {}

  bool decode(TfLiteTensor *const *outputs, size_t count) override;

  const Detection *detections() const { return this->detections_; }
  size_t detection_count() const { return this->detection_count_; }

 protected:
  bool decode_yolo_(const TfLiteTensor *tensor);

  float score_threshold_;
  size_t max_detections_;
  float iou_threshold_;
  Detection *detections_;
  Detection *pool_;
  size_t pool_capacity_;
  size_t detection_count_{0};
  DetectionFormat format_;
};
#endif

}  // namespace esphome::tflite_detection
