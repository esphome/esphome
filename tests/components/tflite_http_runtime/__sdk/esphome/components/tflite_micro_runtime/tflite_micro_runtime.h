#pragma once

// Only this suite's test takes the double: a combined build has the real header on the same path.
#ifndef TFLITE_HTTP_RUNTIME_TEST_DOUBLES
#include_next "esphome/components/tflite_micro_runtime/tflite_micro_runtime.h"
#else

#include <cstddef>
#include <cstdint>
#include "tflite_http_runtime_engine.h"

struct TfLiteTensor {
  uint8_t value;
};

namespace esphome::tflite_output_processor {

class OutputDecoder {
 public:
  virtual ~OutputDecoder() = default;
  virtual bool decode(TfLiteTensor *const *outputs, size_t count) = 0;
};

}  // namespace esphome::tflite_output_processor

namespace esphome::tflite_micro_runtime {

class InputPipeline {};
struct ModelSpec {
  int input_width{0};
};

/// The model adds one to the first byte of the input.
class TFLiteMicroHelper {
 public:
  void set_tensor_arena_size(size_t /*size*/) {}
  void set_output_decoder(tflite_output_processor::OutputDecoder *decoder) { this->decoder_ = decoder; }
  void set_input_pipeline(InputPipeline * /*pipeline*/) {}
  bool set_model(const uint8_t *model, size_t /*size*/, uint32_t /*crc32*/) {
    this->model_ = model;
    return !this->loaded_;
  }
  bool load_model() {
    auto &engine = tflite_http_runtime_testing::engine;
    this->loaded_ = this->model_ != nullptr && engine.load_succeeds;
    this->inferences_ = 0;
    if (this->loaded_)
      ++engine.arenas;
    return this->loaded_;
  }
  bool unload_model() {
    if (!tflite_http_runtime_testing::engine.unload_succeeds)
      return false;
    if (this->loaded_)
      --tflite_http_runtime_testing::engine.arenas;
    this->loaded_ = false;
    return true;
  }
  ModelSpec get_model_spec() const { return {this->loaded_ ? 32 : 0}; }
  bool run(const uint8_t *input, size_t /*size*/) {
    if (++this->inferences_ == tflite_http_runtime_testing::engine.failing_inference)
      return false;
    this->output_.value = input[0] + 1;
    TfLiteTensor *outputs[]{&this->output_};
    return this->decoder_->decode(outputs, 1);
  }

 protected:
  tflite_output_processor::OutputDecoder *decoder_{nullptr};
  const uint8_t *model_{nullptr};
  TfLiteTensor output_{};
  unsigned inferences_{0};
  bool loaded_{false};
};

}  // namespace esphome::tflite_micro_runtime

#endif  // TFLITE_HTTP_RUNTIME_TEST_DOUBLES
