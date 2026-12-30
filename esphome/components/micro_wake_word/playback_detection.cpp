#include "playback_detection.h"

#if defined(USE_ESP32) && defined(USE_MICRO_WAKE_WORD_PLAYBACK)
#include "esphome/core/log.h"

namespace esphome::micro_wake_word {

ESPHOME_LOG_TAG(TAG, "micro_wake_word");

bool PlaybackTarget::update() {
  if (!this->model_->is_enabled()) {
    this->stop();
    return false;
  }
  // The cutoff of the wake word can change at run time.
  this->reference_->set_probability_cutoff(this->model_->get_probability_cutoff());
  if (this->reference_->is_enabled())
    return false;
  this->reference_->enable();
  return true;
}

void PlaybackTarget::stop() {
  if (!this->reference_->is_enabled())
    return;
  this->reference_->disable();
  this->reference_->unload_model();
  this->matched_ = false;
  this->above_ = false;
  this->failed_ = false;
  this->detection_ = {};
}

void PlaybackTarget::restart_stream() {
  this->reference_->restart_playback_stream();
  this->above_ = false;
  this->failed_ = false;
}

void PlaybackTarget::process_playback(const int8_t features[PREPROCESSOR_FEATURE_SIZE], uint32_t time_ms) {
  if (this->failed_ || !this->reference_->is_enabled())
    return;
  if (!this->reference_->perform_streaming_inference(features)) {
    ESP_LOGE(TAG, "Playback inference failed");
    this->failed_ = true;
    return;
  }
  if (!this->reference_->get_unprocessed_probability_status())
    return;
  const bool above = this->reference_->playback_detected();
  if (above) {
    // The microphone can recognize a later part of the same word. Keep the
    // window open while the outgoing word is still above threshold.
    this->matched_ms_ = time_ms;
    this->matched_ = true;
    if (!this->above_) {
      ESP_LOGD(TAG, "Matched '%s' in playback", this->reference_->get_wake_word().c_str());
    }
  }
  this->above_ = above;
}

PlaybackDetection::Result PlaybackTarget::process(DetectionEvent &event, uint32_t now_ms, uint32_t checked_ms,
                                                  uint32_t window_ms) {
  if (this->age_ms(now_ms) > static_cast<int32_t>(window_ms))
    this->matched_ = false;
  // A failed reference never matches, so there is nothing to wait for.
  const bool current = this->failed_ || static_cast<int32_t>(checked_ms - this->detection_.target_ms(now_ms)) >= 0;
  return this->detection_.process(event, now_ms, this->matched_, current);
}

}  // namespace esphome::micro_wake_word
#endif
