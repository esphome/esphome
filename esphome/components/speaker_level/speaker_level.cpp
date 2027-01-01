#include "speaker_level.h"

#include "esphome/core/application.h"
#include "esphome/core/entity_base.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#include <algorithm>
#include <cinttypes>
#include <cmath>

#ifdef USE_ESP32
#include <freertos/task.h>
#endif

namespace esphome::speaker_level {

ESPHOME_LOG_TAG(TAG, "speaker_level");

static constexpr uint8_t COMMAND_START = 1 << 0;
static constexpr uint8_t COMMAND_STOP = 1 << 1;
static constexpr uint8_t COMMAND_FINISH = 1 << 2;
static constexpr uint8_t COMMAND_DRAIN = 1 << 3;
static constexpr uint8_t ALL_COMMANDS = COMMAND_START | COMMAND_STOP | COMMAND_FINISH | COMMAND_DRAIN;

static constexpr uint32_t STATE_TRANSITION_TIMEOUT_MS = 5000;

// INT16_MIN squared, since INT16_MIN^2 > INT16_MAX^2
static constexpr double MAX_SAMPLE_SQUARED = 1073741824.0;

void LevelMeter::reset(uint32_t generation, uint8_t bytes_per_sample, uint8_t channels, uint32_t window_frames) {
  this->generation_ = generation;
  this->bytes_per_sample_ = bytes_per_sample;
  this->window_frames_ = window_frames;
  this->samples_per_window_ = window_frames * channels;
  this->sum_squared_ = 0;
  this->peak_squared_ = 0;
  this->window_samples_ = 0;
  this->end_frame_ = 0;
  this->partial_length_ = 0;
  this->dropped_windows_.store(0, std::memory_order_relaxed);
}

void LevelMeter::add(const uint8_t *data, size_t length) {
  const size_t bytes_per_sample = this->bytes_per_sample_;
  const uint8_t *sample = data;
  const uint8_t *const end = data + length;

  if (this->partial_length_ > 0) {
    while (this->partial_length_ < bytes_per_sample && sample != end)
      this->partial_[this->partial_length_++] = *sample++;
    if (this->partial_length_ < bytes_per_sample)
      return;
    this->add_sample_(this->partial_ + bytes_per_sample - 2);
    this->partial_length_ = 0;
  }

  // Little endian, so the top 16 bits of a sample are its last two bytes
  const uint8_t *const whole_end = sample + (end - sample) / bytes_per_sample * bytes_per_sample;
  for (; sample != whole_end; sample += bytes_per_sample)
    this->add_sample_(sample + bytes_per_sample - 2);

  while (sample != end)
    this->partial_[this->partial_length_++] = *sample++;
}

void LevelMeter::add_sample_(const uint8_t *top_bytes) {
  const int32_t sample = static_cast<int16_t>(encode_uint16(top_bytes[1], top_bytes[0]));
  // Squaring an int16 fits an int32; at full scale a uint32 sum overflows after a few samples, so it is 64 bits
  const uint32_t squared = static_cast<uint32_t>(sample * sample);
  this->peak_squared_ = std::max(this->peak_squared_, squared);
  this->sum_squared_ += squared;

  if (++this->window_samples_ < this->samples_per_window_)
    return;

  this->end_frame_ += this->window_frames_;
  const size_t head = this->head_.load(std::memory_order_relaxed);
  if (head - this->tail_.load(std::memory_order_acquire) < this->windows_.size()) {
    this->windows_[head % this->windows_.size()] = {this->sum_squared_, this->end_frame_, this->peak_squared_,
                                                    this->window_samples_, this->generation_};
    this->head_.store(head + 1, std::memory_order_release);
  } else {
    this->dropped_windows_.fetch_add(1, std::memory_order_relaxed);
  }

  this->sum_squared_ = 0;
  this->peak_squared_ = 0;
  this->window_samples_ = 0;
}

uint32_t LevelMeter::pop_played(uint32_t generation, uint32_t played_frames, LevelWindow &merged) {
  const size_t head = this->head_.load(std::memory_order_acquire);
  size_t tail = this->tail_.load(std::memory_order_relaxed);
  uint32_t count = 0;

  for (; tail != head; ++tail) {
    const LevelWindow &window = this->windows_[tail % this->windows_.size()];
    if (window.generation != generation)
      continue;  // Measured before the output speaker was last started
    // Frame positions wrap after 2^32 frames, so compare the difference
    if (static_cast<int32_t>(played_frames - window.end_frame) < 0)
      break;
    if (count++ == 0) {
      merged = window;
    } else {
      merged.sum_squared += window.sum_squared;
      merged.peak_squared = std::max(merged.peak_squared, window.peak_squared);
      merged.samples += window.samples;
      merged.end_frame = window.end_frame;
    }
  }

  this->tail_.store(tail, std::memory_order_release);
  return count;
}

void SpeakerLevel::setup() {
  this->output_speaker_->add_audio_output_callback([this](uint32_t new_frames, int64_t write_timestamp) {
    this->played_frames_.fetch_add(new_frames, std::memory_order_release);
    this->audio_output_callback_(new_frames, write_timestamp);
  });

  // Nothing to do until a command arrives
  this->disable_loop();
}

void SpeakerLevel::dump_config() {
  ESP_LOGCONFIG(TAG,
                "Speaker Level:\n"
                "  Measurement Duration: %" PRIu32 " ms",
                this->measurement_duration_ms_);
#ifdef USE_SENSOR
  LOG_SENSOR("  ", "Peak", this->peak_sensor_);
  LOG_SENSOR("  ", "RMS", this->rms_sensor_);
#endif
}

void SpeakerLevel::loop() {
  const uint8_t commands = this->commands_.load(std::memory_order_acquire);
  // A stop overrides every other command. A command the current state can't take yet stays pending.
  if (commands & COMMAND_STOP) {
    this->clear_command_(ALL_COMMANDS);
    if (this->state_ != speaker::STATE_STOPPED && this->state_ != speaker::STATE_STOPPING)
      this->enter_stopping_();
  } else {
    if (commands & COMMAND_START) {
      if (this->state_ != speaker::STATE_STARTING && this->state_ != speaker::STATE_STOPPING)
        this->clear_command_(COMMAND_START);
      if (this->state_ == speaker::STATE_STOPPED)
        this->start_output_();
    }
    // A finish or drain sent right after a start waits for the start to complete
    this->forward_when_running_(commands, COMMAND_FINISH);
    this->forward_when_running_(commands, COMMAND_DRAIN);
  }

  const uint32_t now = App.get_loop_component_start_time();
  switch (this->state_) {
    case speaker::STATE_STARTING:
      if (this->output_speaker_->is_running()) {
        this->state_ = speaker::STATE_RUNNING;
      } else if (now - this->state_start_ms_ > STATE_TRANSITION_TIMEOUT_MS) {
        ESP_LOGW(TAG, "Output speaker didn't start");
        this->enter_stopping_();
      }
      break;
    case speaker::STATE_RUNNING:
    case speaker::STATE_IDLE:
      // While paused, played windows wait for playback to resume
      if (!this->output_speaker_->get_pause_state())
        this->publish_played_();
      if (this->output_speaker_->is_stopped()) {
        this->enter_stopped_();
        break;
      }
      // Idle follows the output speaker, which goes idle once a drain has played out
      this->state_ = this->output_speaker_->is_played_out() ? speaker::STATE_IDLE : speaker::STATE_RUNNING;
      if (this->state_ == speaker::STATE_IDLE || this->output_speaker_->get_pause_state())
        this->publish_inactive_();
      break;
    case speaker::STATE_STOPPING:
      if (this->output_speaker_->is_stopped() || now - this->state_start_ms_ > STATE_TRANSITION_TIMEOUT_MS)
        this->enter_stopped_();
      break;
    case speaker::STATE_STOPPED:
      // A command sent after this pass read them re-enables the loop before the next pass
      this->disable_loop();
      break;
  }
}

void SpeakerLevel::forward_when_running_(uint8_t commands, uint8_t command) {
  if (!(commands & command))
    return;
  if (this->state_ == speaker::STATE_RUNNING || this->state_ == speaker::STATE_IDLE) {
    this->clear_command_(command);
    if (command == COMMAND_FINISH) {
      this->output_speaker_->finish();
    } else {
      this->output_speaker_->drain();
    }
  } else if (this->state_ == speaker::STATE_STOPPED) {
    this->clear_command_(command);
  }
}

#ifdef USE_ESP32
size_t SpeakerLevel::play(const uint8_t *data, size_t length, TickType_t ticks_to_wait) {
  const uint32_t generation = this->accepting_generation_();
  if (generation == 0) {
    // Don't let the caller spin while the output speaker starts
    vTaskDelay(ticks_to_wait);
    return 0;
  }
  return this->measure_(data, this->output_speaker_->play(data, length, ticks_to_wait), generation);
}
#endif

size_t SpeakerLevel::play(const uint8_t *data, size_t length) {
  const uint32_t generation = this->accepting_generation_();
  if (generation == 0)
    return 0;
  return this->measure_(data, this->output_speaker_->play(data, length), generation);
}

uint32_t SpeakerLevel::accepting_generation_() {
  if (this->is_stopped())
    this->start();
  if (!this->is_running())
    return 0;
  if (this->audio_stream_info_ != this->started_stream_info_) {
    // set_audio_stream_info() is not virtual, so a new format is passed on by stopping here; the next play() starts
    // the output speaker again in the new format. Checked here, on the thread that set the format.
    this->stop();
    return 0;
  }
  return this->generation_.load(std::memory_order_acquire);
}

size_t SpeakerLevel::measure_(const uint8_t *data, size_t written, uint32_t generation) {
  // The output speaker may have blocked while this speaker stopped and started again. The stream fields are only
  // replaced after a stop has been seen through several loop passes, so they are stable once the stream matches.
  if (written == 0 || generation != this->generation_.load(std::memory_order_acquire) || !this->measuring_stream_)
    return written;
  if (this->meter_.get_generation() != generation) {
    this->meter_.reset(generation, this->started_stream_info_.samples_to_bytes(1),
                       this->started_stream_info_.get_channels(),
                       this->started_stream_info_.ms_to_frames(this->measurement_duration_ms_));
  }
  this->meter_.add(data, written);
  return written;
}

void SpeakerLevel::start() { this->send_command_(COMMAND_START); }
void SpeakerLevel::stop() { this->send_command_(COMMAND_STOP); }
void SpeakerLevel::finish() { this->send_command_(COMMAND_FINISH); }
void SpeakerLevel::drain() { this->send_command_(COMMAND_DRAIN); }

void SpeakerLevel::send_command_(uint8_t command) {
  this->commands_.fetch_or(command, std::memory_order_acq_rel);
  this->enable_loop_soon_any_context();
  App.wake_loop_threadsafe();
}

void SpeakerLevel::clear_command_(uint8_t commands) {
  this->commands_.fetch_and(static_cast<uint8_t>(~commands), std::memory_order_acq_rel);
}

void SpeakerLevel::set_mute_state(bool mute_state) {
  this->mute_state_ = mute_state;
  this->output_speaker_->set_mute_state(mute_state);
}

void SpeakerLevel::set_volume(float volume) {
  this->volume_ = volume;
  this->output_speaker_->set_volume(volume);
}

void SpeakerLevel::start_output_() {
  this->started_stream_info_ = this->audio_stream_info_;
  this->output_speaker_->set_audio_stream_info(this->started_stream_info_);
  this->output_speaker_->start();

  const uint8_t bytes_per_sample = this->started_stream_info_.samples_to_bytes(1);
  this->measuring_stream_ = this->has_sensors_() && bytes_per_sample >= 2;
  if (this->has_sensors_() && !this->measuring_stream_) {
    ESP_LOGW(TAG, "Can't measure %" PRIu8 " bits per sample", this->started_stream_info_.get_bits_per_sample());
  }
  this->played_frames_.store(0, std::memory_order_release);
  // Published after the fields above, which play() reads once it sees the new stream
  this->generation_.fetch_add(1, std::memory_order_release);

  this->state_ = speaker::STATE_STARTING;
  this->state_start_ms_ = App.get_loop_component_start_time();
}

void SpeakerLevel::enter_stopping_() {
  // Set first, so play() stops forwarding before the output speaker stops
  this->state_ = speaker::STATE_STOPPING;
  this->output_speaker_->stop();
  this->state_start_ms_ = App.get_loop_component_start_time();
}

void SpeakerLevel::enter_stopped_() {
  this->state_ = speaker::STATE_STOPPED;
  if (!this->measuring_stream_)
    return;

  this->meter_.clear();
  if (const uint32_t dropped = this->meter_.get_dropped_windows(); dropped > 0) {
    ESP_LOGW(TAG, "Dropped %" PRIu32 " windows, the output speaker buffers more than expected", dropped);
  }
  this->publish_inactive_();
}

void SpeakerLevel::publish_played_() {
#ifdef USE_SENSOR
  LevelWindow merged;
  if (!this->measuring_stream_ ||
      this->meter_.pop_played(this->generation_.load(std::memory_order_relaxed),
                              this->played_frames_.load(std::memory_order_acquire), merged) == 0)
    return;
  // Windows that finished playing in the same loop pass are published together as one longer window
  PUBLISH_STATE(this->peak_sensor_, 10.0f * log10f(static_cast<float>(merged.peak_squared / MAX_SAMPLE_SQUARED)));
  PUBLISH_STATE(this->rms_sensor_, static_cast<float>(10.0 * log10(static_cast<double>(merged.sum_squared) /
                                                                   MAX_SAMPLE_SQUARED / merged.samples)));
  this->inactive_published_ = false;
#endif
}

void SpeakerLevel::publish_inactive_() {
#ifdef USE_SENSOR
  if (this->inactive_published_)
    return;
  // Nothing is heard, like a stopped microphone in sound_level
  PUBLISH_STATE(this->peak_sensor_, NAN);
  PUBLISH_STATE(this->rms_sensor_, NAN);
  this->inactive_published_ = true;
#endif
}

bool SpeakerLevel::has_sensors_() const {
#ifdef USE_SENSOR
  return this->peak_sensor_ != nullptr || this->rms_sensor_ != nullptr;
#else
  return false;
#endif
}

}  // namespace esphome::speaker_level
