#pragma once

#include "esphome/core/defines.h"

#if defined(USE_TFLITE_MICRO_HELPER) && defined(USE_TFLITE_MODEL_DOWNLOAD)

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <span>
#include <tuple>
#include <utility>
#include "esphome/components/http_request/http_request.h"
#include "esphome/components/tflite_micro_runtime/tflite_micro_runtime.h"
#include "esphome/components/tflite_model_loader/http_model.h"
#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "esphome/core/static_task.h"

namespace esphome::tflite_http_runtime {

/// @brief A component that runs a model with TFLiteHttpRuntime::run() implements this.
///
/// Every method is called on the main loop. The listener must exist until on_model_end().
class ModelListener {
 public:
  /// The model is loaded: return the next input. It must stay valid until its on_model_result() or on_model_end().
  /// An empty one ends the run as failed.
  virtual std::span<const uint8_t> get_model_input() = 0;
  /// The outputs of that input can be read, until this returns. Return true to run the loaded model on another input.
  virtual bool on_model_result() { return false; }
  /// The run is over and its memory is free, so the next one can be started here.
  virtual void on_model_end(bool succeeded) = 0;

 protected:
  ~ModelListener() = default;
};

/// @brief Downloads a model into PSRAM, runs it on one or more inputs and frees it.
///
/// A task that exists only during the run downloads, loads and invokes, while the main loop talks to the listener.
class TFLiteHttpRuntime final : public Component {
 public:
  TFLiteHttpRuntime(http_request::HttpRequestComponent *http_request, const char *url, uint32_t crc32,
                    size_t arena_size_seed);

  void setup() override;
  void loop() override;
  void dump_config() override;

  /// Start a run, without blocking. False (logged), and the listener is not called, when one is in progress or the
  /// task cannot be created.
  bool run(ModelListener *listener);
  bool is_running() const { return this->phase_.load(std::memory_order_acquire) != Phase::PHASE_IDLE; }

  /// The input shape of the loaded model, from get_model_input() on; all defaults while none is loaded.
  tflite_micro_runtime::ModelSpec get_model_spec() const { return this->runtime_.get_model_spec(); }
  /// The outputs, valid in on_model_result() and on_result.
  size_t output_count() const { return this->outputs_.count; }
  /// nullptr past the last output.
  const TfLiteTensor *output_tensor(size_t index) const {
    return index < this->outputs_.count ? this->outputs_.tensors[index] : nullptr;
  }

  /// Fill the input tensor through the pipeline of a model kind, which then defines what get_model_input() returns.
  void set_input_pipeline(tflite_micro_runtime::InputPipeline *pipeline) {
    this->runtime_.set_input_pipeline(pipeline);
  }
  /// Decode the outputs of every inference, on the task, with the decoder of a model kind.
  void set_output_decoder(tflite_output_processor::OutputDecoder *decoder) { this->outputs_.decoder = decoder; }

  template<typename F> void add_on_result_callback(F &&callback) {
    this->result_callback_.add(std::forward<F>(callback));
  }

 private:
  /// Who works on the run. A side touches the run's state only in its own phases.
  enum class Phase : uint8_t {
    PHASE_IDLE,      // nothing allocated
    PHASE_LOADING,   // task: download and load
    PHASE_INPUT,     // main loop: ask for an input, the task waits
    PHASE_INVOKING,  // task: fill the tensor, invoke and decode
    PHASE_RESULT,    // main loop: deliver the outputs, the task waits
    PHASE_ENDED,     // main loop: free everything, the task waits or is parked
  };

  /// Keeps the output tensors of the runtime, which passes them to its decoder.
  struct Outputs final : public tflite_output_processor::OutputDecoder {
    static constexpr size_t MAX_OUTPUTS = 8;  // as the runtime
    bool decode(TfLiteTensor *const *outputs, size_t count) override;
    void reset() { this->count = 0; }

    std::array<const TfLiteTensor *, MAX_OUTPUTS> tensors{};
    size_t count{0};
    tflite_output_processor::OutputDecoder *decoder{nullptr};
  };

  static void task(void *param);
  /// On the task: the whole run. Returns only when it failed; otherwise the main loop deletes the waiting task.
  void execute_();
  /// On the task: let the main loop continue in this phase.
  void hand_over_(Phase phase);
  bool load_();
  /// On the main loop: pass the next input to the task, or end the run.
  void request_input_();
  /// On the main loop: false when it has to be tried again.
  bool free_memory_();

  http_request::HttpRequestComponent *http_request_;
  const char *url_;
  uint32_t crc32_;
  // The interpreter in runtime_ points into the model, so the model is declared first and destroyed last.
  tflite_model_loader::HttpModel model_;
  Outputs outputs_;
  // Used as a library: it is not registered, so nothing is loaded at boot.
  tflite_micro_runtime::TFLiteMicroHelper runtime_;

  StaticTask task_;
  ModelListener *listener_{nullptr};  // of the run in progress
  std::span<const uint8_t> input_;
  LazyCallbackManager<void()> result_callback_;
  std::atomic<Phase> phase_{Phase::PHASE_IDLE};
  bool succeeded_{false};
};

/// Runs the model on one input; the next action starts when the memory is free again.
template<typename... Ts> class RunAction final : public Action<Ts...>, public ModelListener {
 public:
  explicit RunAction(TFLiteHttpRuntime *parent) : parent_(parent) {}

  using input_t = std::span<const uint8_t>;
  TEMPLATABLE_VALUE(input_t, data)

  void add_on_error(const std::initializer_list<Action<Ts...> *> &actions) { this->on_error_.add_actions(actions); }

  void play_complex(const Ts &...x) override {
    this->num_running_++;
    // Restarted while the stopped run is still ending: start again once it has
    if (this->args_ && this->run_stops_ != this->stops_ && !(this->restart_ && this->restart_stops_ == this->stops_)) {
      this->restart_.emplace(x...);
      this->restart_stops_ = this->stops_;
      return;
    }
    this->start_(x...);
  }
  void play(const Ts &...x) override { /* ignore - see play_complex */ }

  /// A started run still ends and frees its memory, but nothing follows it.
  void stop() override {
    this->stops_++;
    this->on_error_.stop();
  }

  std::span<const uint8_t> get_model_input() override {
    if (this->run_stops_ != this->stops_)
      return {};  // what stopped the action may have freed the data
    return std::apply([this](auto &...args) { return this->data_.value(args...); }, *this->args_);
  }
  void on_model_end(bool succeeded) override {
    // Moved out first: the actions below may start the next run.
    auto args = std::move(*this->args_);
    this->args_.reset();
    if (this->restart_) {
      auto next = std::move(*this->restart_);
      this->restart_.reset();
      if (this->restart_stops_ == this->stops_)
        std::apply([this](auto &...args) { this->start_(args...); }, next);
      return;
    }
    if (this->run_stops_ == this->stops_)
      std::apply([this, succeeded](auto &...args) { this->finish_(succeeded, args...); }, args);
  }

 protected:
  void start_(const Ts &...x) {
    if (this->parent_->run(this)) {
      this->args_.emplace(x...);
      this->run_stops_ = this->stops_;
      return;
    }
    this->finish_(false, x...);
  }

  void finish_(bool succeeded, const Ts &...x) {
    const uint32_t stops = this->stops_;
    if (!succeeded)
      this->on_error_.play(x...);
    // on_error may have stopped the action, and even restarted it: that invocation is not over yet.
    if (stops == this->stops_)
      this->play_next_(x...);
  }

  TFLiteHttpRuntime *parent_;
  ActionList<Ts...> on_error_;
  optional<std::tuple<stored_trigger_arg_t<Ts>...>> args_;
  optional<std::tuple<stored_trigger_arg_t<Ts>...>> restart_;
  uint32_t stops_{0};      // how often the action was stopped
  uint32_t run_stops_{0};  // stops_ when the run in progress started
  uint32_t restart_stops_{0};
};

}  // namespace esphome::tflite_http_runtime

#endif  // USE_TFLITE_MICRO_HELPER && USE_TFLITE_MODEL_DOWNLOAD
