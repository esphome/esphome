#include "loopback.h"
#include "esphome/core/log.h"
#include <esp_timer.h>

namespace esphome::loopback {

ESPHOME_LOG_TAG(TAG, "loopback");
static constexpr size_t MAX_BLOCK_FRAMES = 480;
static constexpr int64_t BLOCK_US = 10000;
// Allow time for the DMA completion to reach the speaker task before publishing silence.
static constexpr int64_t CALLBACK_MARGIN_US = 30000;

void LoopbackSpeaker::setup() {
  this->ring_ = RAMAllocator<uint8_t>().make_unique_array_for_overwrite(RING_SIZE);
  this->played_queue_ = xQueueCreate(64, sizeof(Played));
  this->output_->add_audio_output_callback([this](uint32_t frames, int64_t end_us) {
    this->on_played_(frames, end_us);
    this->audio_output_callback_(frames, end_us);
  });
  if (!this->ring_ || !this->played_queue_ ||
      xTaskCreate(microphone_task_, "loopback_mic", 8192, this, 3, nullptr) != pdPASS) {
    ESP_LOGE(TAG, "Cannot start playback reference");
    this->status_set_error();
  }
}

void LoopbackSpeaker::sync_stream_() {
  LockGuard lock(this->mutex_);
  if (this->stream_started_)
    return;
  this->output_->set_audio_stream_info(this->audio_stream_info_);
  // A forced stop may discard committed frames without reporting them as played.
  this->played_ = this->committed_;
  this->width_ = this->audio_stream_info_.samples_to_bytes(1);
  this->channels_ = this->audio_stream_info_.get_channels();
  this->rate_matches_ = this->audio_stream_info_.get_sample_rate() == this->rate_ && this->channels_ >= 1 &&
                        this->channels_ <= 2 && this->width_ >= 1 && this->width_ <= 4;
  if (!this->rate_matches_) {
    ESP_LOGW(TAG, "Unsupported playback reference format");
  }
  this->stream_started_ = true;
}

void LoopbackSpeaker::start() {
  this->sync_stream_();
  this->output_->start();
}

size_t LoopbackSpeaker::play(const uint8_t *data, size_t length, TickType_t wait) {
  this->sync_stream_();
  const size_t accepted = this->output_->play(data, length, wait);
  LockGuard lock(this->mutex_);
  if (!accepted) {
    ++this->zero_writes_;
    return 0;
  }
  this->last_write_ms_ = millis();
  this->report_pending_ = true;
  if (accepted < length)
    ++this->partial_writes_;
  // Keep byte offsets even for partial frames. A retried suffix enters the history only once.
  if (this->ring_ && this->rate_matches_) {
    const size_t keep = std::min<size_t>(accepted, RING_SIZE);
    const size_t pos = (this->committed_ + accepted - keep) % RING_SIZE;
    const size_t head = std::min<size_t>(keep, RING_SIZE - pos);
    memcpy(this->ring_.get() + pos, data + accepted - keep, head);
    memcpy(this->ring_.get(), data + accepted - keep + head, keep - head);
  }
  this->committed_ += accepted;
  const int32_t lead = this->committed_ - this->played_;
  if (lead > 0)
    this->max_lead_ = std::max(this->max_lead_, uint32_t(lead));
  return accepted;
}

void LoopbackSpeaker::on_played_(uint32_t frames, int64_t end_us) {
  LockGuard lock(this->mutex_);
  Played event{end_us, this->played_, frames, this->width_, this->channels_};
  this->played_ += frames * this->width_ * this->channels_;
  if (frames && this->rate_matches_ && this->played_queue_ && xQueueSend(this->played_queue_, &event, 0) != pdTRUE)
    ++this->lost_;
}

void LoopbackSpeaker::loop() {
  this->audible_.store(!this->output_->get_mute_state() &&
                       this->output_->get_volume() >= speaker::SILENT_VOLUME_THRESHOLD);
  if (this->output_->is_played_out()) {
    this->state_ = speaker::STATE_IDLE;
  } else if (this->output_->is_running()) {
    this->state_ = speaker::STATE_RUNNING;
  } else if (this->output_->is_stopped() && this->state_ != speaker::STATE_STOPPED) {
    LockGuard lock(this->mutex_);
    this->stream_started_ = false;
    this->state_ = speaker::STATE_STOPPED;
  }
  {
    LockGuard lock(this->mutex_);
    if (this->report_pending_ && millis() - this->last_write_ms_ > 500) {
      ESP_LOGD(TAG,
               "Reference output: %" PRIu32 " partial writes, %" PRIu32 " zero writes, max %" PRIu32 " bytes ahead",
               this->partial_writes_, this->zero_writes_, this->max_lead_);
      this->report_pending_ = false;
      this->partial_writes_ = this->zero_writes_ = this->max_lead_ = 0;
    }
  }
  if (auto lost = this->lost_.exchange(0)) {
    ESP_LOGW(TAG, "Missed %" PRIu32 " playback reference blocks", lost);
  }
}

void LoopbackSpeaker::microphone_task_(void *arg) {
  auto *self = static_cast<LoopbackSpeaker *>(arg);
  int16_t mono[MAX_BLOCK_FRAMES];
  int64_t start = esp_timer_get_time() - CALLBACK_MARGIN_US;
  for (;;) {
    const int64_t available = esp_timer_get_time() - CALLBACK_MARGIN_US - start;
    if (available < BLOCK_US) {
      vTaskDelay(std::max<TickType_t>(1, pdMS_TO_TICKS((BLOCK_US - available) / 1000)));
      continue;
    }
    // Do not replay old audio in a burst after a stalled consumer.
    if (available > 10 * BLOCK_US)
      start += (available / BLOCK_US - 1) * BLOCK_US;
    self->render_(mono, start);
    self->mic_->publish(mono, self->rate_ / 100, start);
    start += BLOCK_US;
  }
}

void LoopbackSpeaker::render_(int16_t *mono, int64_t start_us) {
  const int count = this->rate_ / 100;
  std::fill_n(mono, count, 0);
  Played event;
  while (xQueuePeek(this->played_queue_, &event, 0) == pdTRUE) {
    // Map the end of the DMA write to this microphone block's sample clock.
    const int64_t end = ((event.end_us - start_us) * this->rate_ + 500000) / 1000000;
    const int64_t begin = end - event.frames;
    if (begin >= count)
      break;
    const int first = std::max<int64_t>(0, begin);
    const int last = std::min<int64_t>(count, end);
    if (first < last && this->audible_.load()) {
      const uint32_t stride = event.channels * event.width;
      uint32_t offset = event.offset + (first - begin) * stride;
      LockGuard lock(this->mutex_);
      const uint32_t available = this->committed_ - offset;
      if (available <= RING_SIZE && available >= (last - first) * stride) {
        for (int i = first; i < last; ++i) {
          int32_t sum = 0;
          for (unsigned ch = 0; ch < event.channels; ++ch) {
            // ESPHome PCM is little endian. Use the most significant 16 bits of each channel.
            const uint8_t high = this->ring_[(offset + event.width - 1) % RING_SIZE];
            const uint8_t low = event.width > 1 ? this->ring_[(offset + event.width - 2) % RING_SIZE] : 0;
            sum += static_cast<int16_t>((high << 8) | low);
            offset += event.width;
          }
          mono[i] = sum / event.channels;
        }
      } else {
        ++this->lost_;
      }
    }
    if (end > count)
      break;
    xQueueReceive(this->played_queue_, &event, 0);
  }
}

}  // namespace esphome::loopback
