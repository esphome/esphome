#pragma once

#include <cstddef>
#include <cstdint>
#include "tensorflow/lite/c/common.h"

namespace esphome::tflite_output_processor {

enum class OutputProcessing : uint8_t {
  OUTPUT_PROCESSING_ARGMAX,
  OUTPUT_PROCESSING_SOFTMAX,
  OUTPUT_PROCESSING_QAT_QUANTIZED,
  OUTPUT_PROCESSING_AUTO_DETECT,
};

struct ProcessedOutput {
  float value;
  float confidence;
  bool valid;
};

class OutputDecoder {
 public:
  virtual ~OutputDecoder() = default;
  virtual bool decode(TfLiteTensor *const *outputs, size_t count) = 0;
};

}  // namespace esphome::tflite_output_processor
