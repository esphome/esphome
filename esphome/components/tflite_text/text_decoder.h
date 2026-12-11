#pragma once

#include "esphome/core/defines.h"

#ifdef USE_TFLITE_MICRO_HELPER

#include <cstddef>

#include "esphome/components/tflite_output_processor/output_processor.h"

namespace esphome::tflite_text {

/// @brief Decodes the one output tensor as logits to classify, or as start/end positions.
///
/// A two-entry output is ambiguous (two class logits or two positions), so the
/// configuration says which one the model produces; classification is the default.
class TextDecoder final : public tflite_output_processor::OutputDecoder {
 public:
  /// @param sequence_length  Tokens of the model's input, which a position has to be within.
  TextDecoder(bool position_output, size_t sequence_length)
      : position_output_(position_output), sequence_length_(sequence_length) {}

  bool decode(TfLiteTensor *const *outputs, size_t count) override;

  bool is_position() const { return this->position_; }
  int start() const { return this->start_; }
  int end() const { return this->end_; }
  int class_id() const { return this->class_id_; }
  float confidence() const { return this->confidence_; }

 protected:
  bool position_output_;
  size_t sequence_length_;
  bool position_{false};
  // -1 and a confidence of 0 after a failed decode
  int start_{-1};
  int end_{-1};
  int class_id_{-1};
  float confidence_{0.0f};
};

}  // namespace esphome::tflite_text

#endif  // USE_TFLITE_MICRO_HELPER
