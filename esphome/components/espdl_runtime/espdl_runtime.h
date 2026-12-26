#pragma once

#include "esphome/core/defines.h"

#ifdef USE_ESPDL_RUNTIME

#include "esphome/components/tflite_output_processor/output_processor.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/core/optional.h"

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>

namespace dl {
class Model;
class TensorBase;
}  // namespace dl

namespace esphome::espdl_runtime {

using tflite_output_processor::OutputProcessing;
using tflite_output_processor::ProcessedOutput;

/// Size of a 1xHxWxC (image) input, all zero for another shape or no loaded model.
struct ModelSpec {
  int input_width{0};
  int input_height{0};
  int input_channels{0};
};

/// @brief Fills the model's input tensor from a payload that is not a raw copy of it.
class InputPipeline {
 public:
  virtual ~InputPipeline() = default;
  /// Whether this pipeline can fill the tensor. Checked once, when the model loads.
  virtual bool accepts(dl::TensorBase *input) const = 0;
  /// @return true when the tensor was filled.
  virtual bool fill(dl::TensorBase *input, const uint8_t *src, size_t size) = 0;
};

/// @brief Loads an ESP-DL model from flash and runs it. One input and one output.
///
/// Load, unload and inference are serialized, so they may be called from any task.
class EspdlRuntime final : public Component {
 public:
  /// @param data 16-byte aligned .espdl file in flash.
  EspdlRuntime(const uint8_t *data, size_t size);
  ~EspdlRuntime();

  void setup() override;
  void dump_config() override;

  void set_input_pipeline(InputPipeline *pipeline) { this->input_pipeline_ = pipeline; }
  void set_output_processing(OutputProcessing mode) { this->output_processing_ = mode; }
  void set_scale_factor(float factor) { this->scale_factor_ = factor; }
  void set_max_internal_size(int size) { this->max_internal_size_ = size; }
  void set_param_copy(bool copy) { this->param_copy_ = copy; }
  void set_debug(bool debug) { this->debug_ = debug; }

  bool load_model();
  void unload_model();
  bool is_model_loaded() const { return this->loaded_.load(std::memory_order_acquire) != 0; }

  /// Fill the input through the pipeline, or copy the bytes of the tensor when there
  /// is none, run the model and process its output.
  /// @return nullopt (logged) on failure. A result also reaches the on_result callbacks.
  optional<ProcessedOutput> run_inference(const uint8_t *src_data, size_t src_size);

  ModelSpec get_model_spec();

  /// Called on the main loop with the value and confidence of each result.
  template<typename F> void add_on_result_callback(F &&callback) {
    this->result_callback_.add(std::forward<F>(callback));
  }

 protected:
  bool fill_input_(const uint8_t *src_data, size_t src_size);
  bool prepare_tensors_();
  void release_();

  const uint8_t *model_data_;
  size_t model_length_;
  std::unique_ptr<dl::Model> model_;
  dl::TensorBase *input_{nullptr};   // owned by model_
  dl::TensorBase *output_{nullptr};  // owned by model_
  InputPipeline *input_pipeline_{nullptr};
  /// The dequantized output; unused for a float output, which is read in place.
  std::unique_ptr<float[]> scores_;
  size_t heap_used_{0};
  LazyCallbackManager<void(float, float)> result_callback_;
  int output_count_{0};
  float scale_factor_{1.0f};
  int max_internal_size_{0};
  /// Set on the main task, which constructs the component.
  const TaskHandle_t main_task_{xTaskGetCurrentTaskHandle()};
  Mutex mutex_;
  OutputProcessing output_processing_{OutputProcessing::OUTPUT_PROCESSING_ARGMAX};
  std::atomic<uint8_t> loaded_{0};
  bool param_copy_{true};
  bool debug_{false};
};

}  // namespace esphome::espdl_runtime

#endif  // USE_ESPDL_RUNTIME
