#pragma once

#include "esphome/core/defines.h"

#ifdef USE_TFLITE_MICRO_HELPER

#include <cstddef>
#include <cstdint>

#include "esphome/components/tflite_micro_runtime/tflite_micro_runtime.h"

namespace esphome::tflite_text {

/// @brief Fills a text model's int32 inputs from token ids.
///
/// The model's input order does not say which tensor is which, so the configuration
/// resolves the roles from the tensor names: the token ids, an all-ones attention mask
/// and an all-zero segment mask, each at the index the model gives it (-1 when absent).
class TextInputPipeline final : public tflite_micro_runtime::InputPipeline {
 public:
  void set_roles(int tokens, int mask, int segment) {
    this->tokens_ = tokens;
    this->mask_ = mask;
    this->segment_ = segment;
  }

  bool fill(TfLiteTensor *input, const uint8_t *src, size_t size) override { return false; }
  bool fill_all(TfLiteTensor *const *inputs, size_t count, const uint8_t *src, size_t size) override;
  const char *name() const override { return "text"; }

 protected:
  int tokens_{0};
  int mask_{-1};
  int segment_{-1};
};

}  // namespace esphome::tflite_text

#endif  // USE_TFLITE_MICRO_HELPER
