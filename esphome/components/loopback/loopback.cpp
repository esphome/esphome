#include "loopback.h"

#ifdef USE_ESP32

#include "esphome/core/application.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include <esp_timer.h>

#include <cmath>

namespace esphome::loopback {

ESPHOME_LOG_TAG(TAG, "loopback");
static constexpr size_t MAX_BLOCK_FRAMES = 480;
// The I2S speaker maps volume 0 to 1 linearly onto -49 to 0 dB (SOFTWARE_VOLUME_MIN_DB), so the reference uses the same
// curve. A hardware DAC can use another one; only the balance between merged outputs depends on it.
static constexpr float VOLUME_RANGE_DB = 49.0f;
static constexpr int64_t BLOCK_US = 10000;
// Allow time for the DMA completion to reach the speaker task before publishing silence.
static constexpr int64_t CALLBACK_MARGIN_US = 30000;
// History kept beyond the output's backlog. Covers the rendering delay.
static constexpr uint32_t HISTORY_MARGIN_MS = 100;
// On the core of the wake word inference task, both tasks compete and reference blocks get lost when playback starts.
// Set `task_core: 0` on micro_wake_word to keep them apart.
static constexpr BaseType_t MICROPHONE_TASK_CORE = portNUM_PROCESSORS > 1 ? 1 : tskNO_AFFINITY;

void LoopbackSpeaker::setup() {
  this->output_->add_audio_output_callback([this](uint32_t frames, int64_t end_us) {
    this->on_played_(frames, end_us);
    this->audio_output_callback_(frames, end_us);
  });
  // Nothing renders a loopback merged into one that failed, so it keeps no history. Audio still passes through.
  if (this->merged_into_ != nullptr && this->merged_into_->status_has_error())
    return;
  this->ring_ = RAMAllocator<uint8_t>().make_unique_array_for_overwrite(RING_SIZE);
  // Tasks fill and drain the queue, so its storage can be in PSRAM, like the history.
  this->played_storage_ = RAMAllocator<uint8_t>().make_unique_array_for_overwrite(PLAYED_QUEUE_LENGTH * sizeof(Played));
  if (this->played_storage_) {
    this->played_queue_ = xQueueCreateStatic(PLAYED_QUEUE_LENGTH, sizeof(Played), this->played_storage_.get(),
                                             &this->played_queue_buffer_);
  }
  // A merged loopback is rendered by the task of the one it was merged into.
  if (!this->ring_ || !this->played_queue_ ||
      (!this->merged_into_ && !this->microphone_task_.create(microphone_task, "loopback_mic", 8192, this, 3,
                                                             this->task_stack_in_psram_, MICROPHONE_TASK_CORE))) {
    ESP_LOGE(TAG, "Cannot start playback reference");
    this->status_set_error();
    // Audio still passes through. Nothing would drain the queue, so stop filling it.
    this->release_reference_();
    // Nothing renders the merged loopbacks either. Those set up later skip their history themselves.
    for (auto *merged : this->merged_)
      merged->release_reference_();
    return;
  }
  this->ready_ = 1;
}

void LoopbackSpeaker::release_reference_() {
  this->ready_ = 0;
  LockGuard lock(this->mutex_);
  if (this->played_queue_ != nullptr) {
    vQueueDelete(this->played_queue_);
    this->played_queue_ = nullptr;
  }
  this->played_storage_.reset();
  this->ring_.reset();
}

bool LoopbackSpeaker::sync_stream_() {
  {
    LockGuard lock(this->mutex_);
    if (this->output_->is_stopped()) {
      this->restart_pending_ = 0;
      this->apply_stream_();
      return true;
    }
    if (this->restart_pending_)
      return false;
    if (this->width_ != 0 && this->output_->get_audio_stream_info() == this->audio_stream_info_)
      return true;
    this->restart_pending_ = 1;
  }
  // Even an idle output can keep its driver open. Finish old frames with their original stride.
  this->output_->finish();
  return false;
}

void LoopbackSpeaker::apply_stream_() {
  if (this->output_->get_audio_stream_info() != this->audio_stream_info_)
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
}

void LoopbackSpeaker::start() {
  if (this->sync_stream_())
    this->output_->start();
}

size_t LoopbackSpeaker::stage_(const uint8_t *data, size_t length) {
  if (!this->sync_stream_())
    return 0;
  LockGuard lock(this->mutex_);
  if (!this->ring_ || !this->rate_matches_)
    return length;
  // The output can report frames as played before play() returns, so the history must already
  // hold them. Only write what fits without overwriting history that is not yet rendered.
  const int32_t lead = std::max<int32_t>(0, static_cast<int32_t>(this->committed_ - this->played_));
  // sync_stream_() applied this stream info, so it matches width_ and channels_.
  const uint32_t used = static_cast<uint32_t>(lead) + this->audio_stream_info_.ms_to_bytes(HISTORY_MARGIN_MS);
  const size_t room = used < RING_SIZE ? RING_SIZE - used : 0;
  if (length > room) {
    length = room;
#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_DEBUG
    ++this->throttled_writes_;
#endif
  }
  // Bytes past committed_ are not rendered until play() commits them, and a retried suffix
  // overwrites what the output did not accept.
  const size_t pos = this->committed_ % RING_SIZE;
  const size_t head = std::min<size_t>(length, RING_SIZE - pos);
  memcpy(this->ring_.get() + pos, data, head);
  memcpy(this->ring_.get(), data + head, length - head);
  return length;
}

size_t LoopbackSpeaker::play(const uint8_t *data, size_t length, TickType_t wait) {
  size_t staged = this->stage_(data, length);
  // A full history waits for playback to catch up, as a full output buffer would.
  const TickType_t started = xTaskGetTickCount();
  while (staged == 0 && length > 0 && xTaskGetTickCount() - started < wait) {
    vTaskDelay(1);
    staged = this->stage_(data, length);
  }
  const TickType_t waited = xTaskGetTickCount() - started;
  const size_t accepted = staged ? this->output_->play(data, staged, wait > waited ? wait - waited : 0) : 0;
  LockGuard lock(this->mutex_);
  if (!accepted) {
#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_DEBUG
    ++this->zero_writes_;
#endif
    return 0;
  }
  // Keep byte offsets even for partial frames. A retried suffix enters the history only once.
  this->committed_ += accepted;
#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_DEBUG
  this->last_write_ms_ = millis();
  this->report_pending_ = true;
  if (accepted < length)
    ++this->partial_writes_;
  const int32_t lead = this->committed_ - this->played_;
  if (lead > 0)
    this->max_lead_ = std::max(this->max_lead_, uint32_t(lead));
#endif
  return accepted;
}

void LoopbackSpeaker::on_played_(uint32_t frames, int64_t end_us) {
  LockGuard lock(this->mutex_);
  // I2S recovery and router switches credit dropped frames through the same callback as audible frames.
  Played event{end_us, this->played_, frames, this->width_, this->channels_, this->gain_.load()};
  this->played_ += frames * this->width_ * this->channels_;
  if (frames && this->rate_matches_ && this->played_queue_ && xQueueSend(this->played_queue_, &event, 0) != pdTRUE)
    ++this->lost_;
}

void LoopbackSpeaker::loop() {
  // Outputs merged into one microphone can play at different volumes, so the reference is weighted by them.
  // Any audible volume keeps a gain of at least 1, so a single quiet output still gives a reference.
  const float volume = this->output_->get_volume();
  uint16_t gain = 0;
  if (!this->output_->get_mute_state() && volume >= speaker::SILENT_VOLUME_THRESHOLD) {
    gain = volume >= 1.0f
               ? GAIN_UNITY
               : std::max<uint16_t>(1, static_cast<uint16_t>(lroundf(
                                           GAIN_UNITY * powf(10.0f, (volume - 1.0f) * VOLUME_RANGE_DB / 20.0f))));
  }
  this->gain_.store(gain);
  if (this->output_->is_played_out()) {
    this->state_ = speaker::STATE_IDLE;
  } else if (this->output_->is_running()) {
    this->state_ = speaker::STATE_RUNNING;
  } else if (this->output_->is_stopped()) {
    this->state_ = speaker::STATE_STOPPED;
    if (this->restart_pending_.exchange(0))
      this->start();
  }
#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_DEBUG
  {
    LockGuard lock(this->mutex_);
    // Another task writes last_write_ms_, so it can be newer than the start of this loop.
    const int32_t since_write_ms = App.get_loop_component_start_time() - this->last_write_ms_;
    if (this->report_pending_ && since_write_ms > 500) {
      ESP_LOGD(TAG,
               "Reference output: %" PRIu32 " partial writes, %" PRIu32 " zero writes, %" PRIu32
               " throttled writes, max %" PRIu32 " bytes ahead",
               this->partial_writes_, this->zero_writes_, this->throttled_writes_, this->max_lead_);
      this->report_pending_ = false;
      this->partial_writes_ = this->zero_writes_ = this->throttled_writes_ = this->max_lead_ = 0;
    }
  }
#endif
  if (auto lost = this->lost_.exchange(0)) {
    ESP_LOGW(TAG, "Missed %" PRIu32 " playback reference blocks", lost);
  }
}

void LoopbackSpeaker::microphone_task(void *arg) {
  auto *self = static_cast<LoopbackSpeaker *>(arg);
  int16_t mono[MAX_BLOCK_FRAMES];
  int32_t sum[MAX_BLOCK_FRAMES];
  uint16_t peak[MAX_BLOCK_FRAMES];
  const int count = self->rate_ / 100;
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
    self->mic_->publish(mono, self->render_block_(mono, sum, peak, count, start), start);
    start += BLOCK_US;
  }
}

int LoopbackSpeaker::render_block_(int16_t *mono, int32_t *sum, uint16_t *peak, int count, int64_t start_us) {
  std::fill_n(sum, count, 0);
  // Only an output with a gain adds to sum, so where none plays sum stays 0 and 1 avoids a division by zero.
  std::fill_n(peak, count, 1);
  const bool listening = this->mic_->has_listeners();
  this->render_(sum, peak, count, start_us, listening);
  for (auto *merged : this->merged_)
    merged->render_(sum, peak, count, start_us, listening);
  // In each frame the loudest output keeps its level and quieter ones are scaled down against it. Clamp once, after
  // all are added, so the order of the outputs does not matter.
  for (int i = 0; i < count; ++i)
    mono[i] = static_cast<int16_t>(std::clamp<int32_t>(sum[i] / peak[i], INT16_MIN, INT16_MAX));
  return this->decimate_(mono, count);
}

int LoopbackSpeaker::decimate_(int16_t *mono, int count) const {
  if (this->decimation_ <= 1)
    return count;
  // A plain average is enough of a low-pass filter for the wake word reference.
  const int frames = count / this->decimation_;
  for (int i = 0; i < frames; ++i) {
    int32_t sum = 0;
    for (int j = 0; j < this->decimation_; ++j)
      sum += mono[i * this->decimation_ + j];
    mono[i] = sum / this->decimation_;
  }
  return frames;
}

void LoopbackSpeaker::render_(int32_t *sum, uint16_t *peak, int count, int64_t start_us, bool listening) {
  if (!this->ready_)
    return;
  // After rounding, adjacent events can share a frame. Each frame of this output is added only once.
  int written = 0;
  Played event;
  while (xQueuePeek(this->played_queue_, &event, 0) == pdTRUE) {
    // Map the end of the DMA write to this microphone block's sample clock.
    const int64_t end = ((event.end_us - start_us) * this->rate_ + 500000) / 1000000;
    const int64_t begin = end - event.frames;
    if (begin >= count)
      break;
    const int first = std::max<int64_t>(written, begin);
    const int last = std::min<int64_t>(count, end);
    // Keep the normal lookback when a listener starts, but skip decoding while nobody listens.
    if (first < last && event.gain && listening) {
      const uint32_t stride = event.channels * event.width;
      uint32_t offset = event.offset + (first - begin) * stride;
      LockGuard lock(this->mutex_);
      const uint32_t available = this->committed_ - offset;
      if (available <= RING_SIZE && available >= (last - first) * stride) {
        for (int i = first; i < last; ++i) {
          int32_t sample = 0;
          for (unsigned ch = 0; ch < event.channels; ++ch) {
            // ESPHome PCM is little endian. Use the most significant 16 bits of each channel.
            const uint8_t high = this->ring_[(offset + event.width - 1) % RING_SIZE];
            const uint8_t low = event.width > 1 ? this->ring_[(offset + event.width - 2) % RING_SIZE] : 0;
            sample += static_cast<int16_t>(encode_uint16(high, low));
            offset += event.width;
          }
          sum[i] += sample / event.channels * event.gain;
          peak[i] = std::max(peak[i], event.gain);
        }
        written = last;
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

#endif  // USE_ESP32
