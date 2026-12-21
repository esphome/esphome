#pragma once

#include "esphome/core/defines.h"

#ifdef USE_TFLITE_MICRO_HELPER

#include "esphome/components/tflite_memory_handler/memory_manager.h"
#ifdef USE_TFLITE_MODEL_FILESYSTEM
#include "esphome/components/tflite_model_loader/file_model.h"
#endif
#ifdef USE_TFLITE_MODEL_COMPRESSION
#include "esphome/components/tflite_model_loader/inflated_model.h"
#endif
#include "esphome/components/tflite_model_loader/model_handler.h"
#include "esphome/components/tflite_output_processor/output_processor.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/main_task.h"
#include "esphome/core/optional.h"

#include <atomic>
#include <utility>
#include <vector>
#include "tensorflow/lite/micro/c/common.h"

namespace esphome::tflite_micro_runtime {

using tflite_memory_handler::MemoryManager;
using tflite_model_loader::ImageModelConfig;
using tflite_model_loader::ModelConfig;
using tflite_output_processor::ProcessedOutput;

/// Tensor arena utilization.
struct ArenaStats {
  size_t total_size{0};
  size_t used_bytes{0};
  size_t wasted_bytes{0};
  float efficiency{0.0f};
};

/// Timings and result of the last load_model().
struct LoadStats {
  uint32_t load_start_ms{0};
  uint32_t parse_time_ms{0};  // CRC verify + arena probe
  uint32_t arena_alloc_time_ms{0};
  uint32_t total_load_time_ms{0};
  bool success{false};
};

enum class InputType : uint8_t {
  INPUT_TYPE_UNKNOWN,  // no model loaded, or its input type is unsupported
  INPUT_TYPE_UINT8,
  INPUT_TYPE_INT8,
  INPUT_TYPE_FLOAT32,
};

enum class ArenaHeap : uint8_t {
  ARENA_HEAP_UNKNOWN,  // no arena allocated since setup()
  ARENA_HEAP_INTERNAL,
  ARENA_HEAP_PSRAM,
};

/// IMAGE (4D) input spec, filled only by a loaded model.
struct ModelSpec {
  int input_width{0};
  int input_height{0};
  int input_channels{0};
  InputType input_type{InputType::INPUT_TYPE_UNKNOWN};
};

/// @brief Fills the model's input tensor(s) from a payload.
///
/// A model kind implements this when the input is not a raw byte copy: image frames
/// need channel order and normalization, text needs several int32 tensors.
class InputPipeline {
 public:
  virtual ~InputPipeline() = default;
  /// @return true when the tensors were filled.
  virtual bool fill(TfLiteTensor *input, const uint8_t *src, size_t size) = 0;
  /// The runtime calls this with every input tensor; a kind that fills more
  /// than one (text needs ids, mask and segment) overrides it.
  virtual bool fill_all(TfLiteTensor *const *inputs, size_t count, const uint8_t *src, size_t size) {
    // The single-tensor fallback cannot fill a multi-input model.
    return count == 1 && this->fill(inputs[0], src, size);
  }
  /// Set the size of an incoming frame that a consumer learns at run time, such
  /// as a decoded camera frame. Pipelines that do not scale frames ignore it.
  virtual void set_frame_geometry(int width, int height) {
    (void) width;
    (void) height;
  }
  /// The frame size currently set, 0x0 for none. A pipeline that stores one
  /// overrides this, so a per-run size can be undone.
  virtual void get_frame_geometry(int *width, int *height) const {
    *width = 0;
    *height = 0;
  }
  /// Name for dump_config(), e.g. "image".
  virtual const char *name() const = 0;
};

class TFLiteMicroHelper;
class InferenceSession;

/// Model loading, tensor arena and inference. A Component on its own, so setup()
/// loads the configured model; an audio model is left to its streaming consumer.
class TFLiteMicroHelper : public Component {
 public:
  TFLiteMicroHelper() = default;
  // The interpreter reads the arena in its destructor, so unload it first.
  ~TFLiteMicroHelper() { this->model_handler_.unload(); }

  void setup() override;
#ifdef USE_TFLITE_MODEL_FILESYSTEM
  /// A model file is read in setup(), so that waits for the components that mount filesystems.
  float get_setup_priority() const override {
    return this->model_path_ != nullptr ? setup_priority::DATA - 1.0f : Component::get_setup_priority();
  }
#endif
  /// The boot waits here, a few seconds at most, while another task holds the model or until its file opens:
  /// an SD card starts in its loop().
  bool can_proceed() override;
  void loop() override;
  void dump_config() override;

  /// False when another task holds the model, which the main task does not wait for.
  bool set_tensor_arena_size(size_t size);
  /// Point the helper at the model data in flash and its checksum, in one step.
  /// False while a model is loaded or loading. The build-wide resolver capacity is
  /// fixed from the configured models, so a replacement must not need more slots.
  bool set_model(const uint8_t *model_data, size_t model_size, uint32_t expected_crc32);
#ifdef USE_TFLITE_MODEL_COMPRESSION
  /// set_model() for a model stored as a zlib stream: load_model() inflates it
  /// into RAM and unload_model() frees that copy. The size and checksum are those
  /// of the inflated model.
  bool set_compressed_model(const uint8_t *compressed_data, size_t compressed_size, size_t model_size,
                            uint32_t expected_crc32);
#endif
#ifdef USE_TFLITE_MODEL_FILESYSTEM
  /// set_model() for a model on a mounted filesystem: load_model() reads it into
  /// RAM and unload_model() frees the copy. The file must be the one the firmware
  /// was built with: model_size and expected_crc32 describe it. The path must
  /// outlive the component.
  bool set_model_file(const char *path, size_t model_size, uint32_t expected_crc32);
#endif
  void set_output_processing(tflite_output_processor::OutputProcessing mode) { this->output_processing_ = mode; }
  void set_scale_factor(float f) { this->scale_factor_ = f; }
  void set_debug(bool d) {
    this->debug_ = d;
    this->model_handler_.set_debug(d);
  }

  /// Load the model and allocate the arena; false when one is already loaded.
  bool load_model();
  /// Unload the model and free the arena; true when unloaded on return. Refused
  /// while a result waits for its callback, which reads the output tensors.
  bool unload_model(bool reset_config = false);
  bool is_model_loaded() const { return this->state_.load(std::memory_order_acquire) == LoadState::LOAD_STATE_READY; }

  /// Run the model on whatever is in input_tensor(). Prefer InferenceSession.
  TfLiteStatus invoke();
  /// Tensors of the loaded model; nullptr unless it is READY. Another task can
  /// unload the model between the call and the use; use InferenceSession instead.
  TfLiteTensor *input_tensor();
  const TfLiteTensor *input_tensor() const;
  TfLiteTensor *output_tensor();

  /// The calls below, and invoke(), do not wait on the main loop: they are refused while another task uses this
  /// model or invokes any model.
  bool run_inference_on_buffer(const uint8_t *src_data, size_t src_size);
  /// run_inference_on_buffer() plus output processing; nullopt (logged) on failure. The result is marked
  /// invalid when the output type has no classification mapping.
  optional<ProcessedOutput> run_inference(const uint8_t *src_data, size_t src_size);

  /// Fill through the pipeline when one is set, invoke, then decode every output.
  bool run(const uint8_t *src_data, size_t src_size);
  /// run() with a frame size learned at run time (a decoded camera frame). The
  /// geometry is set under the inference lock before the pipeline fills the tensor.
  bool run(const uint8_t *src_data, size_t src_size, int frame_width, int frame_height);

  /// Called after run() decoded a result, or run_inference() produced one. The
  /// callbacks run on the main loop, synchronously, while the result is reserved:
  /// run() and run_inference() are refused until they return. Read the kind's
  /// decoder, or get_last_result() for a raw model without one. An action that
  /// keeps running after the callback returns (delay, script.execute, defer) is
  /// outside that window: the next inference reuses the tensors and the decoder,
  /// so copy the values it needs or read the entities the callback published.
  template<typename F> void add_on_result_callback(F &&callback) {
    this->result_callback_.add(std::forward<F>(callback));
  }

  void set_input_pipeline(InputPipeline *pipeline) { this->input_pipeline_ = pipeline; }
  /// Leave the load to a streaming consumer; setup() only checks the checksum.
  void set_defer_load(bool defer) { this->defer_load_ = defer; }
  /// Try internal RAM for the tensor arena first, for speed, before the arena_location heap.
  void set_arena_prefer_internal(bool prefer) { this->arena_prefer_internal_ = prefer; }
  void set_output_decoder(tflite_output_processor::OutputDecoder *decoder) { this->output_decoder_ = decoder; }
  /// Resource variables for a stateful (streaming) model; nullptr for a stateless one.
  void set_resource_variables(tflite::MicroResourceVariables *variables) { this->resource_variables_ = variables; }

  /// Model spec of the loaded model; all defaults when none is loaded.
  ModelSpec get_model_spec() const;

  // These read the interpreter, so they report 0 until the model is READY.
  int get_input_width() const;
  int get_input_height() const;
  int get_input_channels() const;
  /// A copy of the loaded model's configuration; defaults when none is loaded.
  ModelConfig get_config() const;
  size_t get_arena_used_bytes() const;

  size_t get_tensor_arena_size() const;
  /// Size the last load asked the allocator for, after probing (not a usage figure).
  size_t get_tensor_arena_size_effective() const;
  size_t get_tensor_arena_size_actual() const;
  size_t get_model_size_bytes() const;
  ArenaStats get_arena_stats() const;
  void report_memory_status();
  LoadStats get_last_load_stats() const;
  /// The first output of the latest run, processed. Invalid after a run() that decodes into a decoder.
  ProcessedOutput get_last_result() const;

#ifdef USE_TFLITE_MODEL_DEBUG
  /// Sweep the model's parameters. Refused while a result waits for its callback,
  /// because the sweep overwrites the tensors that callback reads.
  void debug_test_parameters(const std::vector<std::vector<uint8_t>> &zone_data);
#endif

 private:
  friend class InferenceSession;

  /// Lock the lifecycle mutex, or report a same-task re-entry instead of blocking.
  /// The main task and a task that is invoking a model never block here, whatever `wait` says.
  class LockGuard {
   public:
    /// @param wait false to give up at once when another task holds the lock.
    explicit LockGuard(const TFLiteMicroHelper *helper, bool wait = true);
    ~LockGuard();
    LockGuard(const LockGuard &) = delete;
    LockGuard &operator=(const LockGuard &) = delete;
    bool locked() const { return this->locked_; }
    /// Release the lock early, for a session that turns out to be blocked.
    void unlock();

   private:
    const TFLiteMicroHelper *helper_;
    bool locked_{false};
  };

  /// Reserve the notification slot under the mutex, or refuse this run.
  bool reserve_result_locked_();
  /// Whether a delivered result is still waiting, so the tensors must not change.
  bool result_blocks_inference_locked_() const;
  /// Run on the main loop: deliver the pending result, then clear the slot.
  void dispatch_result_();
  bool on_main_task_() const { return xTaskGetCurrentTaskHandle() == this->main_task_; }
  /// True inside a result callback, where the reserved result is read without the lock.
  bool delivering_on_this_task_() const {
    return this->on_main_task_() && this->dispatching_.load(std::memory_order_acquire);
  }
  bool run_(const uint8_t *src_data, size_t src_size, int frame_width, int frame_height);
  /// Queue the result for delivery and deliver it right away on the main task.
  void finish_run_(bool succeeded);

  int get_input_width_locked_() const;
  int get_input_height_locked_() const;
  int get_input_channels_locked_() const;
  /// Copy raw source bytes into the model's single input tensor.
  bool fill_raw_input_locked_(const uint8_t *src_data, size_t src_size);

  /// Clear the model configuration after the arena and interpreter are gone.
  void reset_config();
  // Word-sized members first; the one-byte fields are grouped so pointers do not
  // each pay for their padding.
  size_t model_length_{0};
  size_t tensor_arena_size_requested_{tflite_model_loader::ModelLoader::DEFAULT_TENSOR_ARENA_SIZE};
  size_t tensor_arena_size_effective_{0};  // after probing; 0 before the first load
  size_t arena_size_probed_{0};            // last proven probe; 0 = probe again
  uint32_t expected_crc32_{0};             // set from __init__.py with the model
  tflite_output_processor::OutputProcessing output_processing_{
      tflite_output_processor::OutputProcessing::OUTPUT_PROCESSING_ARGMAX};
  float scale_factor_{1.0f};
  LoadStats last_load_stats_{};
  ArenaHeap arena_heap_{ArenaHeap::ARENA_HEAP_UNKNOWN};  // cached for reports after an unload
  bool debug_{false};
  bool defer_load_{false};
  bool arena_prefer_internal_{false};
  bool setup_pending_{false};
  uint32_t setup_start_{0};
  // One atomic value, so there is no check-then-act across flags.
  enum class LoadState : uint8_t {
    LOAD_STATE_UNLOADED,
    LOAD_STATE_READY,
  };
  std::atomic<LoadState> state_{LoadState::LOAD_STATE_UNLOADED};

  /// The model in flash, or its inflated copy; nullptr while a compressed model
  /// is not inflated.
  const uint8_t *model_data_{nullptr};
#ifdef USE_TFLITE_MODEL_COMPRESSION
  const uint8_t *compressed_data_{nullptr};  // nullptr for an uncompressed model
  size_t compressed_length_{0};
  tflite_model_loader::InflatedModel inflated_model_;
#endif
#ifdef USE_TFLITE_MODEL_FILESYSTEM
  const char *model_path_{nullptr};  // nullptr for a model built into the firmware
  tflite_model_loader::FileModel file_model_;
#endif
  tflite_model_loader::ModelHandler model_handler_;
  InputPipeline *input_pipeline_{nullptr};
  tflite_output_processor::OutputDecoder *output_decoder_{nullptr};
  tflite::MicroResourceVariables *resource_variables_{nullptr};
  MemoryManager::AllocationResult tensor_arena_allocation_;  // owned here, freed in unload_model()

  /// Each successful run advances pending_epoch_; dispatch_result_() stores the
  /// epoch it delivered.
  std::atomic<uint32_t> pending_epoch_{0};
  std::atomic<uint32_t> dispatched_epoch_{0};
  /// Task holding mutex_, so a log emitted under the lock cannot deadlock the device.
  mutable std::atomic<TaskHandle_t> lock_owner_{nullptr};
  /// Components are constructed on the main task. is_main_loop_thread() is only right after
  /// setup() on some platforms, which would hold back a result of an on_boot run.
  const TaskHandle_t main_task_{xTaskGetCurrentTaskHandle()};
  /// The result run_inference() produced, kept until its callback runs. Invalid
  /// until an inference fills it.
  ProcessedOutput last_result_{0.0f, 0.0f, false};
  /// Null unless a run is configured with `on_result`, so an idle instance pays 4 bytes.
  LazyCallbackManager<void()> result_callback_;

  /// Serializes load, unload, inference and set_model(), so an unload from another
  /// task cannot free the arena while it is in use. The mutex is not recursive, so
  /// a same-task re-entry is rejected by LockGuard instead of deadlocking.
  mutable esphome::Mutex mutex_;
  /// True while the main loop is inside the callback. A run started there is
  /// refused, so the callbacks for the current result all read that result.
  std::atomic<uint8_t> dispatching_{0};
  /// Mirrors is_failed() for other tasks, which must not read the component state the main loop changes.
  std::atomic<uint8_t> setup_failed_{0};
  /// Limits the warning about a failed setup, which every frame of a consumer can reach. Used under the lifecycle lock.
  RateLimiter<60000> setup_failed_warning_;
  /// Set once per re-entry so the nested error log cannot recurse forever.
  mutable std::atomic<uint8_t> reentry_reported_{0};
  /// True from the start of a run until its callback is delivered, so another
  /// task cannot overwrite the decoder before the callbacks read it.
  std::atomic<uint8_t> result_reserved_{0};
  TfLiteStatus invoke_locked_();
  bool run_inference_on_buffer_locked_(const uint8_t *src_data, size_t src_size);
  bool run_locked_(const uint8_t *src_data, size_t src_size);
  /// Decode the loaded model's outputs into output_decoder_, when one is set.
  bool decode_outputs_locked_();

  /// Why the model data does not match the configured checksum, or nullptr.
  /// Inflates a compressed model first.
  const LogString *check_model_integrity_();
  bool load_model_locked_();
  /// Free the RAM copy of a compressed or filesystem model; call once the interpreter is gone.
  void release_model_copy_();
  /// Forget a compressed or filesystem model, when another one replaces it.
  void clear_model_source_();
  bool allocate_tensor_arena_();
  ModelConfig build_config_();
  bool validate_input_tensor_(const uint8_t *src_data, size_t src_size) const;
};

/// @brief Holds the inference lock while a consumer fills the input, invokes and reads
/// the output, so another task cannot unload the interpreter in between.
///
/// Stack-allocate it around the whole raw-inference block:
///
///     InferenceSession session(&helper);
///     if (!session.valid()) return;
///     TfLiteTensor *input = session.input_tensor();
///     ...
///     session.invoke();
///     TfLiteTensor *output = session.output_tensor();
class InferenceSession {
 public:
  explicit InferenceSession(TFLiteMicroHelper *helper) : helper_(helper), guard_(helper) {
    this->locked_ = helper != nullptr && this->guard_.locked();
    // A result waiting for its callback must keep the tensors it describes.
    if (this->locked_ && helper->result_blocks_inference_locked_()) {
      this->guard_.unlock();
      this->locked_ = false;
    }
  }
  ~InferenceSession() = default;
  InferenceSession(const InferenceSession &) = delete;
  InferenceSession &operator=(const InferenceSession &) = delete;

  /// False when the lock could not be taken (called from a log callback).
  bool valid() const { return this->locked_; }
  /// Tensors of the loaded model; nullptr unless a model is loaded.
  TfLiteTensor *input_tensor();
  const TfLiteTensor *input_tensor() const;
  TfLiteTensor *output_tensor();
  /// Run the model on whatever is in input_tensor().
  TfLiteStatus invoke();

 protected:
  TFLiteMicroHelper *helper_;
  TFLiteMicroHelper::LockGuard guard_;
  bool locked_{false};
};

}  // namespace esphome::tflite_micro_runtime

#endif  // USE_TFLITE_MICRO_HELPER
