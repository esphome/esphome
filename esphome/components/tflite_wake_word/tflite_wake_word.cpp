#include "tflite_wake_word.h"

#if defined(USE_TFLITE_MICRO_HELPER) && defined(ESP_PLATFORM)

#include "esphome/core/log.h"

namespace esphome::tflite_wake_word {

ESPHOME_LOG_TAG(TAG, "tflite_wake_word");

WakeWordModel::WakeWordModel(const std::string &id, tflite_audio::TFLiteAudio *detector, const std::string &wake_word,
                             bool default_enabled, bool internal_only)
    : detector_(detector), id_(id), wake_word_(wake_word), enabled_(default_enabled), internal_only_(internal_only) {
  // The same key as ESPHome's micro_wake_word, so a saved choice survives moving a model from it.
  this->pref_ = global_preferences->make_preference<bool>(fnv1_hash(id));
  bool enabled;
  if (this->pref_.load(&enabled))
    this->enabled_ = enabled;
}

void WakeWordModel::enable() {
  this->enabled_ = true;
  if (!this->internal_only_)
    this->pref_.save(&this->enabled_);
}

void WakeWordModel::disable() {
  this->enabled_ = false;
  if (!this->internal_only_)
    this->pref_.save(&this->enabled_);
}

void TFLiteWakeWord::setup() {
  for (WakeWordModel *model : this->wake_word_models_) {
    model->get_detector()->add_on_detection_callback([this, model](uint8_t, uint8_t) { this->on_detection_(model); });
  }
}

void TFLiteWakeWord::dump_config() {
  ESP_LOGCONFIG(TAG,
                "TFLite Wake Word:\n"
                "  Stop after detection: %s\n"
                "  models:",
                YESNO(this->stop_after_detection_));
  for (WakeWordModel *model : this->wake_word_models_) {
    ESP_LOGCONFIG(TAG,
                  "    - Wake Word: %s\n"
                  "      Id: %s\n"
                  "      Probability cutoff: %.2f\n"
                  "      Enabled: %s%s",
                  model->get_wake_word().c_str(), model->get_id().c_str(), model->get_probability_cutoff() / 255.0f,
                  YESNO(model->is_enabled()),
                  model->get_internal_only() ? LOG_STR_LITERAL(" (internal)") : LOG_STR_LITERAL(""));
  }
  if (this->vad_model_ != nullptr) {
    ESP_LOGCONFIG(TAG,
                  "  VAD model:\n"
                  "    Probability cutoff: %.2f",
                  this->vad_model_->get_probability_cutoff() / 255.0f);
  }
}

void TFLiteWakeWord::start() {
  if (this->is_failed()) {
    ESP_LOGW(TAG, "Wake word component is marked as failed. Please check setup logs");
    return;
  }
  if (this->want_running_) {
    ESP_LOGW(TAG, "Wake word detection is already running");
    return;
  }
  ESP_LOGD(TAG, "Starting wake word detection");
  bool any_enabled = false;
  for (const WakeWordModel *model : this->wake_word_models_)
    any_enabled = any_enabled || model->is_enabled();
  if (!any_enabled)
    ESP_LOGW(TAG, "All wake word models are disabled, so nothing will be detected until one is enabled");
  this->want_running_ = true;
  this->enable_loop();
}

void TFLiteWakeWord::stop() {
  if (!this->want_running_)
    return;
  ESP_LOGD(TAG, "Stopping wake word detection");
  this->want_running_ = false;
}

bool TFLiteWakeWord::is_running() const {
  if (this->want_running_)
    return true;
  for (const WakeWordModel *model : this->wake_word_models_) {
    if (model->get_detector()->is_running())
      return true;
  }
  return this->vad_model_ != nullptr && this->vad_model_->is_running();
}

// Enabling, disabling, start() and stop() only record what is wanted. The detectors follow here, on the main loop,
// and the engine loads or unloads their models on its task. The loop runs only while detection is wanted.
void TFLiteWakeWord::loop() {
  this->sync_detectors_();
  // A failed detector stopped itself. All models need the VAD, so any failure ends this run until the next start().
  bool failed = false;
  if (this->vad_model_ != nullptr && this->vad_listening_ && this->vad_model_->has_failed()) {
    ESP_LOGE(TAG, "The VAD model failed");
    failed = true;
  }
  for (const WakeWordModel *model : this->wake_word_models_) {
    if (model->listening_ && model->get_detector()->has_failed()) {
      ESP_LOGE(TAG, "The model for '%s' failed", model->get_detector()->get_wake_word());
      failed = true;
    }
  }
  if (failed) {
    ESP_LOGE(TAG, "Stopping detection");
    this->stop();
    this->sync_detectors_();
  }
  if (!this->want_running_)
    this->disable_loop();
}

void TFLiteWakeWord::sync_detectors_() {
  for (WakeWordModel *model : this->wake_word_models_) {
    const bool listen = this->want_running_ && model->is_enabled();
    if (listen == model->listening_)
      continue;
    model->listening_ = listen;
    if (listen) {
      model->get_detector()->start();
    } else {
      model->get_detector()->stop();
    }
  }
  if (this->vad_model_ != nullptr && this->want_running_ != this->vad_listening_) {
    this->vad_listening_ = this->want_running_;
    if (this->want_running_) {
      this->vad_model_->start();
    } else {
      this->vad_model_->stop();
    }
  }
}

void TFLiteWakeWord::on_detection_(WakeWordModel *model) {
  if (!this->want_running_ || !model->is_enabled())
    return;  // a detection from a slice taken before stop() or disable_model()
  // Before the automation, so that it can start detection again.
  if (this->stop_after_detection_)
    this->stop();
  this->wake_word_detected_trigger_.trigger(model->get_wake_word());
}

std::vector<WakeWordModel *> TFLiteWakeWord::get_wake_words() {
  std::vector<WakeWordModel *> external_wake_word_models;
  external_wake_word_models.reserve(this->wake_word_models_.size());
  for (WakeWordModel *model : this->wake_word_models_) {
    if (!model->get_internal_only())
      external_wake_word_models.push_back(model);
  }
  return external_wake_word_models;
}

}  // namespace esphome::tflite_wake_word

#endif  // USE_TFLITE_MICRO_HELPER && ESP_PLATFORM
