#include "micro_wake_word.h"

#ifdef USE_MICRO_WAKE_WORD_PLAYBACK
#include "esphome/core/hal.h"
#include <esp_timer.h>
#include "esphome/core/log.h"

namespace esphome::micro_wake_word {

ESPHOME_LOG_TAG(TAG, "micro_wake_word");

void MicroWakeWord::set_playback_rejection(microphone::MicrophoneSource *source, WakeWordModel *target,
                                           WakeWordModel *reference, uint32_t window_ms) {
  this->playback_source_ = source;
  this->playback_target_ = target;
  this->playback_model_ = reference;
  this->playback_model_->disable();
  this->playback_window_ms_ = window_ms;
}

void MicroWakeWord::receive_playback_(const microphone::AudioCapture &capture) {
  // A passive source or an in-flight callback can still deliver samples after stop().
  LockGuard lock(this->capture_mutex_);
  if (!this->playback_model_->is_enabled())
    return;
  const size_t frames = capture.data.size() / sizeof(int16_t);
  const auto *samples = reinterpret_cast<const int16_t *>(capture.data.data());
  const int64_t start = capture.capture_time_us != 0
                            ? capture.capture_time_us
                            : esp_timer_get_time() - static_cast<int64_t>(frames) * 1000000 / 16000;
  if (std::abs(start - this->next_capture_us_) > 2000) {
    ++this->playback_block_.sequence;
    this->playback_fill_ = 0;
  }
  this->next_capture_us_ = start + static_cast<int64_t>(frames) * 1000000 / 16000;
  for (size_t offset = 0; offset < frames;) {
    size_t n = std::min(frames - offset, 160 - this->playback_fill_);
    memcpy(this->playback_block_.samples + this->playback_fill_, samples + offset, n * sizeof(int16_t));
    this->playback_fill_ += n;
    offset += n;
    if (this->playback_fill_ != 160)
      continue;
    this->playback_fill_ = 0;
    auto &block = this->playback_block_;
    block.time_ms = (start + static_cast<int64_t>(offset) * 1000000 / 16000) / 1000;
    // Keep trailing silence long enough to flush the frontend, then skip inference until audio returns.
    if (std::any_of(std::begin(block.samples), std::end(block.samples), [](int16_t s) { return s != 0; })) {
      this->silent_blocks_ = 0;
    }
    if (this->silent_blocks_ < 100) {
      if (xQueueSend(this->playback_queue_, &block, 0) != pdTRUE) {
        // The sequence gap restarts the reference stream when the next block arrives.
        ++this->playback_dropped_;
      }
      ++this->silent_blocks_;
    }
    this->playback_received_ms_.store(block.time_ms);
    ++block.sequence;
  }
}

void MicroWakeWord::stop_playback_() {
  if (!this->playback_model_->is_enabled())
    return;
  this->playback_model_->disable();
  this->playback_model_->unload_model();
  FrontendReset(&this->playback_frontend_);
  this->playback_matched_ = false;
  this->playback_failed_ = false;
  this->playback_above_ = false;
  this->ignoring_playback_ = false;
  this->holding_detection_ = false;

  // Drain any callback already in progress before discarding the partial block and queue.
  LockGuard lock(this->capture_mutex_);
  xQueueReset(this->playback_queue_);
  this->playback_fill_ = 0;
  this->silent_blocks_ = 0;
  this->playback_received_ms_.store(0);
}

void MicroWakeWord::process_playback_(uint32_t microphone_ms) {
  if (this->playback_matched_ && microphone_ms - this->matched_ms_ > this->playback_window_ms_)
    this->playback_matched_ = false;
  PlaybackBlock block;
  for (unsigned i = 0; i < 8 && xQueuePeek(this->playback_queue_, &block, 0); ++i) {
    if (static_cast<int32_t>(block.time_ms - microphone_ms) > 0)
      break;
    xQueueReceive(this->playback_queue_, &block, 0);
    if (block.sequence != this->next_sequence_) {
      FrontendReset(&this->playback_frontend_);
      this->playback_model_->restart_playback_stream();
      this->playback_failed_ = false;
      this->playback_above_ = false;
      this->playback_matched_ = false;
    }
    this->next_sequence_ = block.sequence + 1;
    if (this->playback_failed_)
      continue;
    size_t offset = 0;
    while (offset < 160) {
      int8_t features[PREPROCESSOR_FEATURE_SIZE];
      size_t used;
      const bool ready =
          this->generate_features_(this->playback_frontend_, block.samples + offset, 160 - offset, features, &used);
      offset += used;
      if (!ready)
        continue;
      if (!this->playback_model_->perform_streaming_inference(features)) {
        ESP_LOGE(TAG, "Playback inference failed");
        this->playback_matched_ = false;
        this->playback_failed_ = true;
        break;
      }
      if (!this->playback_model_->get_unprocessed_probability_status())
        continue;
      const bool above = this->playback_model_->playback_detected();
      if (above) {
        // The microphone can recognize a later part of the same word. Keep the
        // window open while the outgoing word is still above threshold.
        this->matched_ms_ = block.time_ms;
        this->playback_matched_ = true;
        if (!this->playback_above_) {
          ESP_LOGD(TAG, "Matched '%s' in playback", this->playback_model_->get_wake_word().c_str());
        }
      }
      this->playback_above_ = above;
    }
  }
  // A delayed reference can catch up to the first detection even if it always trails the microphone.
  const uint32_t target_ms = this->holding_detection_ ? this->hold_since_ms_ : microphone_ms;
  const bool queued_behind =
      xQueuePeek(this->playback_queue_, &block, 0) == pdTRUE && static_cast<int32_t>(block.time_ms - target_ms) <= 0;
  // A failed reference never matches, so there is nothing to wait for.
  this->playback_current_ =
      this->playback_failed_ ||
      (!queued_behind && static_cast<int32_t>(this->playback_received_ms_.load() - target_ms) >= 0);
}

}  // namespace esphome::micro_wake_word
#endif
