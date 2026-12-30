#include "micro_wake_word.h"

#ifdef USE_MICRO_WAKE_WORD_PLAYBACK
#include <esp_timer.h>
#include "esphome/core/log.h"

namespace esphome::micro_wake_word {

ESPHOME_LOG_TAG(TAG, "micro_wake_word");

void MicroWakeWord::receive_playback_(const microphone::AudioCapture &capture) {
  // A passive source or an in-flight callback can still deliver samples after stop().
  LockGuard lock(this->capture_mutex_);
  if (!this->playback_running_())
    return;
  const size_t frames = capture.data.size() / sizeof(int16_t);
  const auto *samples = reinterpret_cast<const int16_t *>(capture.data.data());
  const int64_t start =
      capture.capture_time_us != 0 ? capture.capture_time_us : esp_timer_get_time() - samples_to_us(frames);
  if (std::abs(start - this->next_capture_us_) > 2000) {
    ++this->playback_block_.sequence;
    this->playback_fill_ = 0;
  }
  this->next_capture_us_ = start + samples_to_us(frames);
  for (size_t offset = 0; offset < frames;) {
    size_t n = std::min(frames - offset, PLAYBACK_BLOCK_FRAMES - this->playback_fill_);
    memcpy(this->playback_block_.samples + this->playback_fill_, samples + offset, n * sizeof(int16_t));
    this->playback_fill_ += n;
    offset += n;
    if (this->playback_fill_ != PLAYBACK_BLOCK_FRAMES)
      continue;
    this->playback_fill_ = 0;
    auto &block = this->playback_block_;
    block.time_ms = (start + samples_to_us(offset)) / 1000;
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
  if (!this->playback_running_())
    return;
  for (auto &target : this->playback_targets_)
    target.stop();
  FrontendReset(&this->playback_frontend_);

  // Drain any callback already in progress before discarding the partial block and queue.
  LockGuard lock(this->capture_mutex_);
  xQueueReset(this->playback_queue_);
  this->playback_fill_ = 0;
  this->silent_blocks_ = 0;
  this->playback_received_ms_.store(0);
}

void MicroWakeWord::process_playback_(uint32_t microphone_ms) {
  PlaybackBlock &block = this->inference_block_;
  for (unsigned i = 0; i < PLAYBACK_QUEUE_LENGTH && xQueuePeek(this->playback_queue_, &block, 0); ++i) {
    if (static_cast<int32_t>(block.time_ms - microphone_ms) > 0)
      break;
    xQueueReceive(this->playback_queue_, &block, 0);
    if (block.sequence != this->next_sequence_) {
      FrontendReset(&this->playback_frontend_);
      for (auto &target : this->playback_targets_)
        target.restart_stream();
    }
    this->next_sequence_ = block.sequence + 1;
    size_t offset = 0;
    while (offset < PLAYBACK_BLOCK_FRAMES) {
      size_t used;
      const bool ready = this->generate_features_(this->playback_frontend_, block.samples + offset,
                                                  PLAYBACK_BLOCK_FRAMES - offset, this->features_buffer_, &used);
      offset += used;
      if (!ready)
        continue;
      for (auto &target : this->playback_targets_)
        target.process_playback(this->features_buffer_, block.time_ms);
    }
  }
  // Read the received time before the queue: a block that arrives in between then counts as not checked.
  this->playback_checked_ms_ = this->playback_received_ms_.load();
  if (xQueuePeek(this->playback_queue_, &block, 0) == pdTRUE)
    this->playback_checked_ms_ = block.time_ms - 1;
}

}  // namespace esphome::micro_wake_word
#endif
