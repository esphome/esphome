#pragma once

#include "esphome/core/defines.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

#ifdef USE_TFLITE_MICRO_HELPER
#include "esphome/components/tflite_output_processor/output_processor.h"
#endif

namespace esphome::tflite_ctc {

/// What ctc_greedy_decode() returns when a score is NaN, which no other score compares with.
static constexpr size_t CTC_NAN_SCORE = SIZE_MAX;

/// @brief Greedy CTC decoding of a steps x classes score matrix.
///
/// Takes the best class of each step, collapses repeats and drops the blank, so a
/// class that appears twice in a row in the result had a blank between its steps.
///
/// @param ids    Receives up to @p steps class ids.
/// @param score  `score(index)` returns the value at step * classes + class.
/// @return the number of ids written, or CTC_NAN_SCORE.
template<typename Score>
size_t ctc_greedy_decode(uint16_t *ids, size_t steps, size_t classes, size_t blank, Score &&score) {
  size_t count = 0;
  size_t previous = blank;
  for (size_t step = 0; step < steps; step++) {
    size_t best = 0;
    float best_score = score(step * classes);
    bool nan = std::isnan(best_score);
    for (size_t index = 1; index < classes; index++) {
      const float value = score(step * classes + index);
      nan |= std::isnan(value);
      if (value > best_score) {
        best = index;
        best_score = value;
      }
    }
    if (nan)
      return CTC_NAN_SCORE;
    if (best != blank && best != previous)
      ids[count++] = static_cast<uint16_t>(best);
    previous = best;
  }
  return count;
}

/// The position of a class in a label list, which leaves out the blank.
inline size_t ctc_label_index(size_t class_id, size_t blank) { return class_id > blank ? class_id - 1 : class_id; }

/// @brief Joins the labels of decoded ids into @p out, always NUL-terminated.
///
/// Stops before the first label that does not fit whole.
///
/// @return the length of the whole text without the NUL, as snprintf(): @p size or more means it was cut short.
inline size_t ctc_join_labels(char *out, size_t size, const uint16_t *ids, size_t count, const char *const *labels,
                              size_t blank) {
  size_t length = 0;
  size_t written = 0;
  for (size_t i = 0; i < count; i++) {
    const char *label = labels[ctc_label_index(ids[i], blank)];
    const size_t label_length = strlen(label);
    // Once a label is left out, written stays behind length and nothing more is copied.
    if (written == length && length + label_length < size) {
      memcpy(out + written, label, label_length);
      written += label_length;
    }
    length += label_length;
  }
  if (size != 0)
    out[written] = '\0';
  return length;
}

/// @brief Checks that an output tensor holds values the scores can be read from.
///
/// A quantized tensor without a usable scale would read as the same score for every class.
///
/// @return nullptr when it does, else what is wrong with it.
inline const char *ctc_data_error(const void *data, bool quantized, float scale) {
  if (data == nullptr)
    return "has no data";
  if (quantized && !(std::isfinite(scale) && scale > 0.0f))
    return "is quantized without a usable scale";
  return nullptr;
}

/// @brief Checks the shape of an output tensor against what the buffers were sized for.
///
/// The labels hold one entry for each class but the blank, so another class count would read past them.
///
/// @return nullptr when the shape is [1, steps, classes] and fits, else what is wrong with it.
inline const char *ctc_shape_error(const int *dims, int rank, size_t classes, size_t capacity) {
  if (rank != 3 || dims[0] != 1 || dims[1] <= 0 || dims[2] <= 1)
    return "is not [1, steps, classes]";
  if (static_cast<size_t>(dims[2]) != classes)
    return "does not have the class count of the model the firmware was built for";
  if (static_cast<size_t>(dims[1]) > capacity)
    return "has more steps than the buffer holds";
  return nullptr;
}

#ifdef USE_TFLITE_MICRO_HELPER
/// @brief Decodes a [1, steps, classes] output into a sequence of class ids.
class CtcDecoder final : public tflite_output_processor::OutputDecoder {
 public:
  /// @param classes  Classes of the model's output, the blank included.
  /// @param ids      Storage for @p capacity ids, one per step, from code generation.
  CtcDecoder(size_t blank, size_t classes, uint16_t *ids, size_t capacity)
      : blank_(blank), classes_(classes), ids_(ids), capacity_(capacity) {}
  /// One label per class other than the blank; code generation passes a static array.
  void set_labels(const char *const *labels) { this->labels_ = labels; }

  bool decode(TfLiteTensor *const *outputs, size_t count) override;

  const uint16_t *ids() const { return this->ids_; }
  size_t id_count() const { return this->id_count_; }
  /// Write the labels of the decoded ids into @p out; empty without labels.
  /// @return the length of the whole text, as ctc_join_labels(): @p size or more means it was cut short.
  size_t text(char *out, size_t size) const;

 protected:
  size_t blank_;
  size_t classes_;
  const char *const *labels_{nullptr};
  uint16_t *ids_;
  size_t capacity_;
  size_t id_count_{0};
};
#endif

}  // namespace esphome::tflite_ctc
