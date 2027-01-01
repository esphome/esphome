#include "espdl_runtime.h"

#ifdef USE_ESPDL_RUNTIME

#include "esphome/components/tflite_invoke_lock/invoke_lock.h"
#include "esphome/core/log.h"

#include "dl_model_base.hpp"

#include <esp_heap_caps.h>

#include <cmath>
#include <cstring>

namespace esphome::espdl_runtime {

ESPHOME_LOG_TAG(TAG, "espdl_runtime");

/// More scores than a classifier has; larger outputs are refused.
static constexpr int MAX_CLASSES = 1024;

EspdlRuntime::EspdlRuntime(const uint8_t *data, size_t size) : model_data_(data), model_length_(size) {}
// Defined here, where dl::Model is complete.
EspdlRuntime::~EspdlRuntime() = default;

void EspdlRuntime::setup() {
  // Waits even on the main task: before the first load no inference holds the lock for long.
  LockGuard lock(this->mutex_);
  // Not mark_failed(): load_model() may succeed later, and a failed component's deferred
  // on_result calls are dropped.
  if (!this->load_locked_())
    this->status_set_error(LOG_STR("Model did not load"));
}

bool EspdlRuntime::lock_(std::unique_lock<Mutex> &lock) {
  if (xTaskGetCurrentTaskHandle() != this->main_task_) {
    lock.lock();
    return true;
  }
  return lock.try_lock();
}

bool EspdlRuntime::load_model() {
  // Nothing to do, also while another task runs the model.
  if (this->is_model_loaded())
    return true;
  std::unique_lock<Mutex> lock(this->mutex_, std::defer_lock);
  if (!this->lock_(lock)) {
    ESP_LOGW(TAG, "Model is busy, not loaded");
    return false;
  }
  return this->load_locked_();
}

bool EspdlRuntime::load_locked_() {
  if (this->model_ != nullptr)
    return true;

  const size_t free_before = heap_caps_get_free_size(MALLOC_CAP_8BIT);
  this->model_ = std::make_unique<dl::Model>(reinterpret_cast<const char *>(this->model_data_),
                                             fbs::MODEL_LOCATION_IN_FLASH_RODATA, this->max_internal_size_,
                                             dl::MEMORY_MANAGER_GREEDY, nullptr, this->param_copy_);
  if (!this->prepare_tensors_()) {
    this->release_();
    return false;
  }
  const size_t free_after = heap_caps_get_free_size(MALLOC_CAP_8BIT);
  this->heap_used_ = free_before > free_after ? free_before - free_after : 0;
  this->loaded_.store(1, std::memory_order_release);
  // Deferred: the status belongs to the main loop, and any task may load.
  if (this->status_has_error())
    this->defer([this]() { this->status_clear_error(); });
#ifdef USE_ESPDL_RUNTIME_DEBUG
  if (this->debug_) {
    // Profiling runs every layer, so it needs the lock of an inference.
    tflite_invoke_lock::InvokeLock invoke_lock(xTaskGetCurrentTaskHandle() != this->main_task_);
    if (invoke_lock.acquired()) {
      this->model_->profile();
    } else {
      ESP_LOGW(TAG, "Another model is running, not profiled");
    }
  }
#endif
  return true;
}

bool EspdlRuntime::prepare_tensors_() {
  // A model that failed to load has no tensors.
  if (this->model_->get_inputs().size() != 1 || this->model_->get_outputs().size() != 1) {
    ESP_LOGE(TAG, "Model did not load, or does not have one input and one output");
    return false;
  }
  this->input_ = this->model_->get_inputs().begin()->second;
  this->output_ = this->model_->get_outputs().begin()->second;

  const auto out_type = this->output_->dtype;
  if (out_type != dl::DATA_TYPE_FLOAT && out_type != dl::DATA_TYPE_INT8 && out_type != dl::DATA_TYPE_INT16) {
    ESP_LOGE(TAG, "Unsupported output type: %s", this->output_->get_dtype_string());
    return false;
  }
  const int classes = this->output_->get_size();
  if (classes <= 0 || classes > MAX_CLASSES) {
    ESP_LOGE(TAG, "Unsupported number of outputs: %d", classes);
    return false;
  }
  if (this->input_pipeline_ != nullptr && !this->input_pipeline_->accepts(this->input_))
    return false;

  this->output_count_ = classes;
  if (out_type != dl::DATA_TYPE_FLOAT) {
    this->scores_ = RAMAllocator<float>().make_unique_array_for_overwrite(classes);
    if (!this->scores_) {
      ESP_LOGE(TAG, "No memory for %d scores", classes);
      return false;
    }
  }
  const auto &shape = this->input_->shape;
  if (shape.size() == 4 && shape[0] == 1) {
    LockGuard lock(this->spec_mutex_);
    this->spec_ = {shape[2], shape[1], shape[3]};
  }
  return true;
}

void EspdlRuntime::release_() {
  this->loaded_.store(0, std::memory_order_release);
  {
    LockGuard lock(this->spec_mutex_);
    this->spec_ = {};
  }
  this->input_ = nullptr;
  this->output_ = nullptr;
  this->model_.reset();
  this->scores_.reset();
  this->output_count_ = 0;
  this->heap_used_ = 0;
}

bool EspdlRuntime::unload_model() {
  std::unique_lock<Mutex> lock(this->mutex_, std::defer_lock);
  if (!this->lock_(lock)) {
    ESP_LOGW(TAG, "Model is busy, not unloaded");
    return false;
  }
  this->release_();
  return true;
}

ModelSpec EspdlRuntime::get_model_spec() {
  // A lock of its own, never held during an inference
  LockGuard lock(this->spec_mutex_);
  return this->spec_;
}

bool EspdlRuntime::fill_input_(const uint8_t *src_data, size_t src_size) {
  if (this->input_pipeline_ != nullptr)
    return this->input_pipeline_->fill(this->input_, src_data, src_size);
  const size_t needed = this->input_->get_bytes();
  if (src_size != needed) {
    ESP_LOGE(TAG, "Input is %zu bytes, the model needs %zu", src_size, needed);
    return false;
  }
  std::memcpy(this->input_->get_element_ptr(), src_data, src_size);
  return true;
}

optional<ProcessedOutput> EspdlRuntime::run_inference(const uint8_t *src_data, size_t src_size) {
  ProcessedOutput result{0.0f, 0.0f, false};
  {
    // The main loop does not wait out another task's inference, of this model or of another.
    std::unique_lock<Mutex> lock(this->mutex_, std::defer_lock);
    if (!this->lock_(lock)) {
      ESP_LOGD(TAG, "Model is busy");
      return {};
    }
    if (this->model_ == nullptr) {
      ESP_LOGE(TAG, "Model not loaded");
      return {};
    }
    if (src_data == nullptr) {
      ESP_LOGE(TAG, "No input data");
      return {};
    }
    // Filled on every run: ESP-DL may reuse the input memory for later layers.
    if (!this->fill_input_(src_data, src_size))
      return {};
    {
      tflite_invoke_lock::InvokeLock invoke_lock(xTaskGetCurrentTaskHandle() != this->main_task_);
      if (!invoke_lock.acquired()) {
        ESP_LOGD(TAG, "Another model is running");
        return {};
      }
      this->model_->run();
    }

    const int count = this->output_count_;
    const float *scores = this->scores_.get();
    if (this->output_->dtype == dl::DATA_TYPE_FLOAT) {
      scores = this->output_->get_element_ptr<float>();
    } else {
      const float scale = std::ldexp(1.0f, this->output_->get_exponent());
      if (this->output_->dtype == dl::DATA_TYPE_INT8) {
        const auto *output = this->output_->get_element_ptr<int8_t>();
        for (int i = 0; i < count; i++)
          this->scores_[i] = output[i] * scale;
      } else {
        const auto *output = this->output_->get_element_ptr<int16_t>();
        for (int i = 0; i < count; i++)
          this->scores_[i] = output[i] * scale;
      }
    }
    result = tflite_output_processor::process_output(scores, count, this->output_processing_, this->scale_factor_,
                                                     this->debug_);
  }
  // process_output() logs why a result is invalid.
  if (!result.valid)
    return {};
  // Deferred, so the callbacks run on the main loop with no lock held, whichever task ran the model.
  this->defer([this, value = result.value, confidence = result.confidence]() {
    this->result_callback_.call(value, confidence);
  });
  return result;
}

void EspdlRuntime::dump_config() {
  ESP_LOGCONFIG(TAG,
                "ESP-DL Runtime:\n"
                "  Model size: %zu bytes\n"
                "  Image input: %s\n"
                "  Heap used: %zu bytes",
                this->model_length_, YESNO(this->input_pipeline_ != nullptr), this->heap_used_);
}

}  // namespace esphome::espdl_runtime

#endif  // USE_ESPDL_RUNTIME
