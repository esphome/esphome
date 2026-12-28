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
#include <mutex>
#include <utility>
#include <vector>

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
/// The runtime logs nothing when a method returns false, so the implementation says why.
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
/// The main task never waits for them: the call fails while another task is in one.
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
  /// Does nothing: callers that also drive TFLite runtimes need it to build.
  void debug_test_parameters(const std::vector<std::vector<uint8_t>> &) {}

  /// @return false (logged) when the model did not load, or is busy on the main task.
  bool load_model();
  /// @return false (logged) when the model is busy on the main task, which leaves it loaded.
  bool unload_model();
  bool is_model_loaded() const { return this->loaded_.load(std::memory_order_acquire) != 0; }

  /// Fill the input through the pipeline, or copy the bytes of the tensor when there
  /// is none, run the model and process its output.
  /// On the main task it does not wait while another task runs a model.
  /// @return nullopt (logged) on failure or when busy. A result also reaches the on_result callbacks.
  optional<ProcessedOutput> run_inference(const uint8_t *src_data, size_t src_size);

  ModelSpec get_model_spec();

  /// Called on the main loop with the value and confidence of each result.
  template<typename F> void add_on_result_callback(F &&callback) {
    this->result_callback_.add(std::forward<F>(callback));
  }

 protected:
  bool fill_input_(const uint8_t *src_data, size_t src_size);
  bool prepare_tensors_();
  /// Takes mutex_, waiting for it only off the main task.
  bool lock_(std::unique_lock<Mutex> &lock);
  bool load_locked_();
  void release_();

  const uint8_t *model_data_;
  size_t model_length_;
  std::unique_ptr<dl::Model> model_;
  dl::TensorBase *input_{nullptr};   // owned by model_
  dl::TensorBase *output_{nullptr};  // owned by model_
  InputPipeline *input_pipeline_{nullptr};
  /// The dequantized output; unused for a float output, which is read in place.
  RAMUniquePtr<float[]> scores_;
  size_t heap_used_{0};
  LazyCallbackManager<void(float, float)> result_callback_;
  int output_count_{0};
  float scale_factor_{1.0f};
  int max_internal_size_{0};
  /// Set on the main task, which constructs the component.
  const TaskHandle_t main_task_{xTaskGetCurrentTaskHandle()};
  Mutex mutex_;
  Mutex spec_mutex_;  // guards spec_ only
  ModelSpec spec_;
  OutputProcessing output_processing_{OutputProcessing::OUTPUT_PROCESSING_ARGMAX};
  std::atomic<uint8_t> loaded_{0};
  bool param_copy_{true};
  bool debug_{false};
};

}  // namespace esphome::espdl_runtime

#endif  // USE_ESPDL_RUNTIME
