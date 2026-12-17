#include "usb_audio_speaker.h"

#ifdef USE_USB_AUDIO

#include <algorithm>
#include <cinttypes>

#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "esp_err.h"
#include "esp_timer.h"
#include "sdkconfig.h"

namespace esphome::usb_audio {

ESPHOME_LOG_TAG(TAG, "usb_audio.spk");

static constexpr size_t MAX_TIMEOUT_RETRIES = 4;
// Zeros are silence for the signed PCM the driver streams; 240 is a whole number of frames for every format.
static constexpr uint8_t SILENCE[240] = {};

void USBAudioSpeaker::setup() {
  const auto &info = this->usb_stream_info_;
  this->write_chunk_ = info.frames_to_bytes(std::max<uint32_t>(info.bytes_to_frames(this->buffer_size_ / 4), 1));
  // The driver sends 1 ms packets, grouped into transfers it keeps in flight.
  this->frame_bytes_ = info.frames_to_bytes(1);
  this->packet_bytes_ = info.frames_to_bytes(info.get_sample_rate() / 1000);
  this->packet_frac_ = info.get_sample_rate() % 1000;
  this->transfer_bytes_ = info.frames_to_bytes((info.get_sample_rate() + 999) / 1000 * CONFIG_UAC_NUM_PACKETS_PER_URB);
  this->transfer_us_ = CONFIG_UAC_NUM_PACKETS_PER_URB * 1000;
  this->in_flight_us_ = CONFIG_UAC_NUM_ISOC_URBS * this->transfer_us_;
  // About 10 ms per report, like the I2S speaker's DMA buffers.
  this->report_frames_ = std::max<uint32_t>(info.get_sample_rate() / 100, 1);
  // start(), stop() and finish() wake the loop.
  this->disable_loop();
}

void USBAudioSpeaker::dump_config() {
  ESP_LOGCONFIG(TAG,
                "USB Speaker:\n"
                "  Sample rate: %" PRIu32 " Hz\n"
                "  Bits per sample: %u\n"
                "  Channels: %u\n"
                "  Buffer size: %" PRIu32 "\n"
                "  Write timeout: %" PRIu32 " ms",
                this->usb_stream_info_.get_sample_rate(), this->usb_stream_info_.get_bits_per_sample(),
                this->usb_stream_info_.get_channels(), this->buffer_size_, this->write_timeout_ms_);
}

void USBAudioSpeaker::loop() {
  this->deliver_reports_();
  const uint8_t commands = this->commands_.exchange(0);
  if (commands & COMMAND_STOP) {
    this->stop_();
  }
  if (this->state_ == speaker::STATE_STOPPED) {
    if (this->writes_in_flight_ != 0) {
      // A write from before the stop may still count its bytes; start once it has, unless a stop() came since.
      // A finish() that came with the start is held with it.
      if ((commands & COMMAND_START) &&
          this->update_commands_(commands & (COMMAND_START | COMMAND_FINISH), 0, COMMAND_STOP)) {
        // Not disabled, so loop() retries at its normal pace.
        return;
      }
    } else {
      // A write that finished after the stop counted bytes the suspend dropped; report them before any new stream.
      if (this->ring_bytes_ != 0) {
        this->credit_dropped_();
      }
      if (commands & COMMAND_START) {
        portENTER_CRITICAL(&this->taken_lock_);
        // Resuming resets the driver's accumulator, then prepares every transfer, which advances it by their packets.
        this->packet_frac_accum_ =
            CONFIG_UAC_NUM_ISOC_URBS * CONFIG_UAC_NUM_PACKETS_PER_URB * this->packet_frac_ % 1000;
        this->last_finish_us_ = 0;
        // Idle windows start now, not at the previous stream's last transfer.
        const uint32_t now_us = micros();
        this->last_taken_us_ = now_us;
        this->last_event_us_ = now_us;
        portEXIT_CRITICAL(&this->taken_lock_);
        this->state_ = speaker::STATE_STARTING;
        // Answers through on_stream_state() now or once the device connects.
        this->parent_->resume(Endpoint::SPEAKER);
      }
    }
  }

  if (commands & COMMAND_FINISH) {
    if (this->is_played_out()) {
      // Nothing left to pad or wait for.
      this->stop_();
    } else if (this->is_running()) {
      this->begin_finishing_();
    } else if (this->state_ == speaker::STATE_STARTING) {
      // The stream is still starting; on_stream_state() finishes it once it runs.
      this->finish_after_start_ = true;
    }
  }
  if (this->finishing_ && this->pad_remaining_ > 0) {
    this->pad_with_silence_();
  }
  const bool settling = this->settle_stale_count_();
  // has_buffered_data_() turns false once the driver has taken the last whole transfer and it has had time to play;
  // a write still in flight may add more, and a count still settling may hold a transfer below transfer_bytes_.
  if (this->finishing_ && this->pad_remaining_ == 0 && this->writes_in_flight_ == 0 && !settling &&
      !this->has_buffered_data_()) {
    // Audio written after the finish padding leaves a tail; pad it too, or its frames are never reported.
    this->pad_remaining_ = this->audio_tail_bytes_();
    if (this->pad_remaining_ == 0) {
      this->stop_();
    }
  }
  if (this->is_running()) {
    // A finishing speaker stops instead of going idle.
    const speaker::State next =
        (this->finishing_ || this->has_unplayed_audio()) ? speaker::STATE_RUNNING : speaker::STATE_IDLE;
    if (next != this->state_) {
      ESP_LOGV(TAG, "%s", next == speaker::STATE_IDLE ? LOG_STR_LITERAL("Idle") : LOG_STR_LITERAL("Playing"));
      this->state_ = next;
    }
  }
  // Once the caller's audio has left the ring, the loop watches the last transfers play so the speaker can go idle.
  // Before that, the take that empties the ring queues a report, which wakes it.
  const bool playing_out = this->state_ == speaker::STATE_RUNNING && this->writes_in_flight_ == 0 &&
                           this->ring_bytes_ <= this->ring_padding_;
  if (!this->finishing_ && !this->flush_tail_() && !settling && !playing_out) {
    this->disable_loop();
  }
}

// Called with taken_lock_ held.
void USBAudioSpeaker::queue_report_(int64_t finish_us) {
  this->report_frames_pending_ += this->unreported_frames_;
  this->report_finish_us_ = finish_us;
  this->unreported_frames_ = 0;
}

// Called with taken_lock_ held. The accumulator mirrors the driver's packet sizing at fractional sample rates.
uint32_t USBAudioSpeaker::next_transfer_bytes_(uint32_t &accum) const {
  uint32_t size = 0;
  for (int i = 0; i < CONFIG_UAC_NUM_PACKETS_PER_URB; i++) {
    accum += this->packet_frac_;
    size += this->packet_bytes_;
    if (accum >= 1000) {
      size += this->frame_bytes_;
      accum -= 1000;
    }
  }
  return size;
}

// Less than the next transfer of the caller's audio: the driver parks its transfers until the ring holds a whole one.
uint32_t USBAudioSpeaker::audio_tail_bytes_() {
  // No transfer is larger than transfer_bytes_, so a full transfer in the ring rules a tail out without the lock.
  const uint32_t ring = this->ring_bytes_;
  if (!this->is_running() || ring >= this->transfer_bytes_ || ring <= this->ring_padding_) {
    return 0;
  }
  portENTER_CRITICAL(&this->taken_lock_);
  uint32_t accum = this->packet_frac_accum_;
  const uint32_t next = this->next_transfer_bytes_(accum);
  portEXIT_CRITICAL(&this->taken_lock_);
  return ring < next ? next - ring : 0;
}

// A take on the driver's task of a write still being counted looks like a park. Once no write or transfer event has
// come for the in-flight time, the driver holds less than a transfer, so replay takes until that is counted.
// True while waiting for the bus to idle.
bool USBAudioSpeaker::settle_stale_count_() {
  // Relaxed outside the lock: a stale read only delays the check under it, and play() wakes loop() after counting.
  constexpr auto relaxed = std::memory_order_relaxed;
  if (!this->is_running() || this->ring_bytes_.load(relaxed) == 0) {
    return false;
  }
  if (this->bus_busy_<relaxed>()) {
    return true;
  }
  portENTER_CRITICAL(&this->taken_lock_);
  // Again under the lock, where the event time is published.
  if (this->bus_busy_<std::memory_order_seq_cst>()) {
    portEXIT_CRITICAL(&this->taken_lock_);
    return true;
  }
  // The missed takes played by the last driver event, so they are replayed and reported finished there.
  const int64_t now_us = esp_timer_get_time();
  const int64_t event_us = now_us - static_cast<uint32_t>(static_cast<uint32_t>(now_us) - this->last_event_us_);
  while (true) {
    uint32_t accum = this->packet_frac_accum_;
    const uint32_t size = this->next_transfer_bytes_(accum);
    const uint32_t padding_now = this->ring_padding_;
    const uint32_t ring = this->ring_bytes_;
    if (ring < size) {
      break;
    }
    this->take_(ring, padding_now, size, accum, event_us);
  }
  this->last_finish_us_ = event_us;
  this->queue_report_(event_us);
  portEXIT_CRITICAL(&this->taken_lock_);
  this->deliver_reports_();
  return false;
}

// Pads an audio tail to a whole transfer once the bus has gone idle, so the driver takes it and the frames get
// reported; a caller that stops mid-transfer (the mixer at the end of a stream) would otherwise wait for them forever.
// Returns true while a tail is still pending, so loop() keeps running.
bool USBAudioSpeaker::flush_tail_() {
  // After a drain no more audio is coming, so the tail is padded behind the transfers in flight, without a gap.
  const auto tail_waits = [this]() { return this->within_in_flight_(this->last_taken_us_) && !this->drain_requested_; };
  // Padding behind transfers in flight waits for the driver to take it. Writes stay held until then, so the padding
  // stays at the end of the ring; with no take for the in-flight time, nothing will take it.
  const auto padding_waits = [this]() {
    return this->ring_padding_ != 0 && this->within_in_flight_(this->last_taken_us_);
  };
  if (this->flushing_ && this->pad_remaining_ == 0) {
    if (padding_waits()) {
      return true;
    }
    this->flushing_ = false;
  }
  if (this->audio_tail_bytes_() == 0) {
    return false;
  }
  // Padding must sit at the end of the ring, so no caller write may interleave with it: the flag is raised before the
  // in-flight count is read and play_internal_() reads it after raising the count, so one side always sees the other.
  if (!this->flushing_) {
    if (tail_waits()) {
      return true;
    }
    this->flushing_ = true;
    // Checked again with writes held: a write that finished meanwhile cancelled the drain.
    if (this->writes_in_flight_ > 0 || tail_waits()) {
      this->flushing_ = false;
      return true;
    }
    this->pad_remaining_ = this->audio_tail_bytes_();
  }
  // A busy driver can cut the padding short; the hold stays until the rest is written on a later pass.
  this->pad_with_silence_();
  if (this->pad_remaining_ > 0 || padding_waits()) {
    return true;
  }
  // The driver took the padded transfer: no tail is left.
  this->flushing_ = false;
  return false;
}

void USBAudioSpeaker::request_(uint8_t set, uint8_t clear) {
  this->update_commands_(set, clear, 0);
  this->enable_loop_soon_any_context();
}

// One update, so loop() never sees the clear without the set; skipped (false) while any of `unless` is pending.
bool USBAudioSpeaker::update_commands_(uint8_t set, uint8_t clear, uint8_t unless) {
  uint8_t commands = this->commands_;
  while (!(commands & unless)) {
    if (this->commands_.compare_exchange_weak(commands, static_cast<uint8_t>((commands & ~clear) | set))) {
      return true;
    }
  }
  return false;
}

void USBAudioSpeaker::start() {
  if (this->state_ == speaker::STATE_STARTING || this->is_running()) {
    return;
  }
  this->request_(COMMAND_START, COMMAND_STOP);
}

void USBAudioSpeaker::stop() { this->request_(COMMAND_STOP, COMMAND_START | COMMAND_FINISH); }

void USBAudioSpeaker::finish() { this->request_(COMMAND_FINISH, 0); }

void USBAudioSpeaker::drain() {
  this->drain_requested_ = true;
  this->enable_loop_soon_any_context();
}

void USBAudioSpeaker::begin_finishing_() {
  if (this->finishing_) {
    return;
  }
  this->finishing_ = true;
  // finish() pads the last transfer itself, so a tail flush that was cut short hands over to it.
  this->flushing_ = false;
  this->pad_remaining_ = this->transfer_bytes_;
  // loop() pads the last transfer and stops once the audio has played.
  this->enable_loop();
}

void USBAudioSpeaker::stop_() {
  this->finishing_ = false;
  this->flushing_ = false;
  this->finish_after_start_ = false;
  this->pad_remaining_ = 0;
  if (this->state_ == speaker::STATE_STOPPED) {
    return;
  }
  this->parent_->suspend(Endpoint::SPEAKER);
  this->state_ = speaker::STATE_STOPPED;
  this->credit_dropped_();
}

// Reports the audio a suspend dropped as played, like the I2S speaker: the mixer waits for every frame it wrote.
void USBAudioSpeaker::credit_dropped_() {
  portENTER_CRITICAL(&this->taken_lock_);
  // One exchange, since a write's count of audio does not take the lock.
  const uint32_t ring = this->ring_bytes_.exchange(0);
  this->unreported_frames_ +=
      this->usb_stream_info_.bytes_to_frames(ring - std::min<uint32_t>(this->ring_padding_, ring));
  this->ring_padding_ = 0;
  this->queue_report_(esp_timer_get_time());
  portEXIT_CRITICAL(&this->taken_lock_);
  this->deliver_reports_();
}

void USBAudioSpeaker::on_stream_state(StreamEvent event) {
  if (event == StreamEvent::RUNNING) {
    if (this->state_ == speaker::STATE_STARTING) {
      this->state_ = speaker::STATE_RUNNING;
      if (this->finish_after_start_) {
        this->finish_after_start_ = false;
        this->begin_finishing_();
      }
      // loop() moves to idle if nothing is written.
      this->enable_loop();
    }
    return;
  }
  // Playback stops on a lost device as well as a failed start; the next start() opens it again.
  if (event == StreamEvent::LOST && this->state_ == speaker::STATE_RUNNING) {
    ESP_LOGW(TAG, "USB device disconnected, stopping playback");
  }
  this->stop_();
}

size_t USBAudioSpeaker::play(const uint8_t *data, size_t length, TickType_t ticks_to_wait) {
  // 0 ticks is one non-blocking pass; portMAX_DELAY is capped by the configured write timeout.
  const uint32_t budget_ms = ticks_to_wait == portMAX_DELAY ? this->write_timeout_ms_ : pdTICKS_TO_MS(ticks_to_wait);
  return this->play_internal_(data, length, budget_ms);
}

// Callers such as voice_assistant and rtttl call this from loop(), so it never blocks.
size_t USBAudioSpeaker::play(const uint8_t *data, size_t length) { return this->play(data, length, 0); }

size_t USBAudioSpeaker::play_internal_(const uint8_t *data, size_t length, uint32_t budget_ms) {
  if (this->audio_stream_info_ != this->usb_stream_info_) {
    // Playing it through the configured stream would change the speed and channel layout.
    if (!this->format_mismatch_.exchange(true)) {
      const auto &info = this->audio_stream_info_;
      ESP_LOGE(TAG,
               "Audio format (%" PRIu32 " Hz, %u bits, %u channels) does not match the USB stream; use a resampler "
               "speaker",
               info.get_sample_rate(), info.get_bits_per_sample(), info.get_channels());
    }
    if (budget_ms > 0) {
      vTaskDelay(pdMS_TO_TICKS(budget_ms));
    }
    return 0;
  }
  this->format_mismatch_ = false;

  if (!this->is_running()) {
    this->start();
    // Wait out the budget so a pipeline task retrying play() does not spin.
    if (budget_ms > 0) {
      vTaskDelay(pdMS_TO_TICKS(budget_ms));
    }
    return 0;
  }

  // Counted before the hub's handle is read, so the hub never closes the device under this call.
  this->writes_in_flight_.fetch_add(1);
  // This audio cancels an earlier drain, so its tail waits for the bus to run dry again. Cleared after the in-flight
  // count rises, so a drain loop() already saw is checked again; a drain() during this write comes after this audio.
  this->drain_requested_ = false;

  // Runs on the caller's task, so the cached loop time does not apply.
  const uint32_t start_ms = millis();
  uint32_t now = start_ms;
  size_t written = 0;
  size_t timeout_retries = 0;
  while (written < length) {
    const uint32_t elapsed = now - start_ms;
    if (budget_ms > 0 && elapsed >= budget_ms) {
      break;
    }
    const size_t chunk =
        this->flushing_ ? 0 : std::min<size_t>({length - written, this->write_chunk_, this->ring_room_()});
    if (chunk == 0) {
      // Back-pressure: wait for the driver to take a transfer, or for loop() to finish padding a tail.
      if (budget_ms == 0) {
        break;
      }
      vTaskDelay(1);
      now = millis();
      continue;
    }
    const uint32_t timeout_ms = budget_ms > 0 ? budget_ms - elapsed : 0;
    const esp_err_t err = this->write_(data + written, chunk, timeout_ms, false);
    now = millis();
    if (err == ESP_OK) {
      written += chunk;
      timeout_retries = 0;
    } else if (err == ESP_ERR_INVALID_STATE) {
      // The device went away.
      break;
    } else if (err != ESP_ERR_TIMEOUT) {
      ESP_LOGW(TAG, "Write error: %s", esp_err_to_name(err));
      break;
    } else if (budget_ms == 0 || ++timeout_retries >= MAX_TIMEOUT_RETRIES) {
      // A full driver buffer is back-pressure; the caller retries.
      break;
    }
  }
  this->writes_in_flight_.fetch_sub(1);
  // For settle_stale_count_(), the tail flush and leaving idle; a write that stored nothing changed none of them.
  if (written != 0 && (this->ring_bytes_ != 0 || this->state_ == speaker::STATE_IDLE)) {
    this->enable_loop_soon_any_context();
  }
  return written;
}

size_t USBAudioSpeaker::ring_room_() const {
  // Whole frames up to buffer_size_. ring_bytes_ is never below the real fill, so a write of this much does not wait.
  const uint32_t ring = this->ring_bytes_;
  const uint32_t room = ring < this->buffer_size_ ? this->buffer_size_ - ring : 0;
  return room - room % this->frame_bytes_;
}

esp_err_t USBAudioSpeaker::write_(const uint8_t *data, size_t length, uint32_t timeout_ms, bool padding) {
  // Counted once stored, so the count never falls below the real fill: by a take inside the write, else on return.
  TaskHandle_t none = nullptr;
  const bool tracked = this->writer_task_.compare_exchange_strong(none, xTaskGetCurrentTaskHandle());
  if (tracked) {
    this->pending_bytes_ = length;
    this->pending_padding_ = padding;
  }
  const esp_err_t err = this->parent_->write_speaker(data, length, timeout_ms);
  if (tracked) {
    // 0 if a take inside the write counted them.
    length = this->pending_bytes_.exchange(0);
    this->writer_task_ = nullptr;
  }
  // A failed write stored nothing, since the driver only writes whole chunks.
  if (err != ESP_OK) {
    return err;
  }
  if (padding) {
    // Locked, so a take never sees the padding's ring bytes without the padding.
    portENTER_CRITICAL(&this->taken_lock_);
    this->count_(length, true);
    portEXIT_CRITICAL(&this->taken_lock_);
  } else {
    this->count_(length, false);
  }
  return err;
}

void USBAudioSpeaker::count_(uint32_t length, bool padding) {
  this->ring_bytes_.fetch_add(length);
  if (padding) {
    this->ring_padding_.fetch_add(length);
  }
}

void USBAudioSpeaker::pad_with_silence_() {
  if (!this->is_running()) {
    this->pad_remaining_ = 0;
    return;
  }
  // Counted before the hub's handle is read, so the hub never closes the device under this call.
  this->writes_in_flight_.fetch_add(1);
  const size_t piece = sizeof(SILENCE) - sizeof(SILENCE) % this->usb_stream_info_.frames_to_bytes(1);
  while (this->pad_remaining_ > 0) {
    const size_t chunk = std::min<size_t>({this->pad_remaining_, piece, this->ring_room_()});
    if (chunk == 0 || this->write_(SILENCE, chunk, 0, true) != ESP_OK) {
      // A full buffer; the rest is written on a later loop().
      break;
    }
    this->pad_remaining_ -= chunk;
  }
  this->writes_in_flight_.fetch_sub(1);
}

void USBAudioSpeaker::on_transfer_taken() {
  bool report = false;
  portENTER_CRITICAL(&this->taken_lock_);
  // Sampled and published under the lock, so event times only move forward and settling sees a consistent one.
  const int64_t now_us = esp_timer_get_time();
  this->last_event_us_ = static_cast<uint32_t>(now_us);
  // Only a take on the writer's task comes after the driver stored the write.
  const TaskHandle_t writer = this->writer_task_;
  if (writer != nullptr && writer == xTaskGetCurrentTaskHandle()) {
    this->count_(this->pending_bytes_.exchange(0), this->pending_padding_);
  }
  // Mirror the driver: the next transfer is CONFIG_UAC_NUM_PACKETS_PER_URB packets, and the driver takes it only when
  // the ring buffer holds all of it; otherwise it parks the transfer until the next write.
  uint32_t accum = this->packet_frac_accum_;
  const uint32_t size = this->next_transfer_bytes_(accum);
  const uint32_t padding_now = this->ring_padding_;
  const uint32_t ring = this->ring_bytes_;
  // A tail left behind (less than the next transfer of the caller's audio) is flushed from loop() once the bus idles.
  bool tail = ring < size && ring > padding_now;
  if (ring >= size) {
    const uint32_t left = ring - size;
    uint32_t next_accum = accum;
    tail = left < this->transfer_bytes_ && left > padding_now && left < this->next_transfer_bytes_(next_accum);
    report = this->take_(ring, padding_now, size, accum, now_us);
  }
  portEXIT_CRITICAL(&this->taken_lock_);
  if (report || tail) {
    // The listeners can block, so loop() calls them; the frames and their finish time travel together, so the delay
    // does not change what they compute.
    this->enable_loop_soon_any_context();
  }
}

// Called with taken_lock_ held. Returns true when frames were queued for loop() to report.
bool USBAudioSpeaker::take_(uint32_t ring, uint32_t padding_now, uint32_t size, uint32_t accum, int64_t now_us) {
  this->packet_frac_accum_ = accum;
  this->ring_bytes_.fetch_sub(size);
  // Padding sits at the end of the ring and is not the caller's audio, so it is not reported.
  const uint32_t padding = std::min(padding_now, ring);
  const uint32_t audio = std::min(size, ring - padding);
  if (audio < size) {
    this->ring_padding_.fetch_sub(std::min(size - audio, padding));
  }
  this->last_taken_us_ = static_cast<uint32_t>(now_us);
  // While streaming, a transfer finishes one transfer after the previous one, however late this runs, but no later
  // than the transfers in flight allow; on an idle bus it plays right away.
  const int64_t finish_us = this->last_finish_us_ < now_us
                                ? now_us + this->transfer_us_
                                : std::min(this->last_finish_us_ + this->transfer_us_, now_us + this->in_flight_us_);
  this->last_finish_us_ = finish_us;
  this->unreported_frames_ += this->usb_stream_info_.bytes_to_frames(audio);
  // Batched like the I2S speaker's DMA buffers: about every 10 ms, and once the caller's audio runs out.
  if (this->unreported_frames_ > 0 && (this->unreported_frames_ >= this->report_frames_ || audio == ring - padding)) {
    this->queue_report_(finish_us);
    return true;
  }
  return false;
}

void USBAudioSpeaker::deliver_reports_() {
  portENTER_CRITICAL(&this->taken_lock_);
  const uint32_t frames = this->report_frames_pending_;
  const int64_t finish_us = this->report_finish_us_;
  this->report_frames_pending_ = 0;
  portEXIT_CRITICAL(&this->taken_lock_);
  if (frames > 0) {
    this->audio_output_callback_(frames, finish_us);
  }
}

// since_us is read before the clock, so an event landing in between cannot make the difference negative.
bool USBAudioSpeaker::within_in_flight_(uint32_t since_us) const { return micros() - since_us < this->in_flight_us_; }

bool USBAudioSpeaker::has_buffered_data_() const {
  // The driver still holds a whole transfer to take, or one it took has not finished playing. Less than a transfer
  // stays in the ring buffer until the next write.
  return this->is_running() &&
         (this->ring_bytes_ >= this->transfer_bytes_ || this->within_in_flight_(this->last_taken_us_));
}

bool USBAudioSpeaker::has_buffered_data() const { return this->has_buffered_data_(); }

bool USBAudioSpeaker::has_unplayed_audio() const {
  // A write in flight may have stored audio it has not counted yet. Read before the counts: a write counts its bytes
  // before its in-flight count drops.
  if (this->writes_in_flight_ != 0) {
    return true;
  }
  // Unlike has_buffered_data_(), counts a tail shorter than a transfer. Under the lock, a transfer is either still
  // counted in the ring or its finish time is in, and padding never shows in one count without the other.
  portENTER_CRITICAL(&this->taken_lock_);
  const bool unplayed = this->ring_bytes_ > this->ring_padding_ || esp_timer_get_time() < this->last_finish_us_;
  portEXIT_CRITICAL(&this->taken_lock_);
  return unplayed;
}

// The hub's worker sends volume and mute to the device.
void USBAudioSpeaker::set_volume(float volume) {
  speaker::Speaker::set_volume(volume);
  this->parent_->set_speaker_volume_level(volume);
}

void USBAudioSpeaker::set_mute_state(bool mute_state) {
  speaker::Speaker::set_mute_state(mute_state);
  this->parent_->set_speaker_mute_state(mute_state);
}

}  // namespace esphome::usb_audio

#endif
