#pragma once

#include <functional>
#include "tensorflow/lite/micro/c/common.h"

namespace esphome::tflite_runtime_testing {
/// What the engine double does next, and how often it ran.
struct Engine {
  TfLiteType output_type{kTfLiteFloat32};
  TfLiteStatus invoke_status{kTfLiteOk};
  bool load_succeeds{true};
  bool allocation_succeeds{true};
  bool inflate_succeeds{true};
  bool crc_succeeds{true};
  bool processing_succeeds{true};
  bool file_read_succeeds{true};
  unsigned file_copies{0};      // model files still held in RAM
  unsigned inflated_copies{0};  // inflated models still held
  unsigned invocations{0};
  unsigned unloads{0};
  std::function<void()> during_invoke;
  std::function<void()> during_arena_query;
};
inline Engine engine;
}  // namespace esphome::tflite_runtime_testing
