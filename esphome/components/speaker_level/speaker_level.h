#pragma once

#include "esphome/components/audio/audio.h"
#include "esphome/components/speaker/speaker.h"
#include "esphome/core/component.h"
#include "esphome/core/defines.h"

#ifdef USE_SENSOR
#include "esphome/components/sensor/sensor.h"
#endif

#ifdef USE_ESP32
#include <freertos/FreeRTOS.h>
#endif

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>

namespace esphome::speaker_level {

/// One measured window. ``end_frame`` is the stream position just after the window's last frame.
struct LevelWindow {
  uint64_t sum_squared;
  uint32_t end_frame;
  uint32_t peak_squared;
  uint32_t samples;
  uint32_t generation;  // The stream the window belongs to
};

/// Measures fixed-length windows of 16, 24 or 32-bit PCM and queues the results until they are played.
/// Only the top 16 bits of each sample are used, which is plenty for a level in dB.
/// ``reset`` and ``add`` are the single producer, ``pop_played`` and ``clear`` the single consumer; the two sides
/// may run on different threads.
class LevelMeter {
 public:
  /// Gives the queue its storage. Call once, before any other method.
  void init(std::span<LevelWindow> windows) { this->windows_ = windows; }

  /// Producer: starts measuring stream ``generation``. The consumer drops windows of any other stream.
  void reset(uint32_t generation, uint8_t bytes_per_sample, uint8_t channels, uint32_t window_frames);

  /// Producer: measures ``length`` bytes of interleaved audio. A sample split across two calls is joined.
  void add(const uint8_t *data, size_t length);

  /// Consumer: merges every queued window of stream ``generation`` that ends at or before ``played_frames`` into
  /// ``merged``, and drops queued windows of other streams.
  /// @return The number of windows merged; ``merged`` is only written when this is not 0.
  uint32_t pop_played(uint32_t generation, uint32_t played_frames, LevelWindow &merged);

  /// Consumer: drops every queued window.
  void clear() { this->tail_.store(this->head_.load(std::memory_order_acquire), std::memory_order_release); }

  /// Producer side: the stream being measured, 0 before the first reset.
  uint32_t get_generation() const { return this->generation_; }
  uint32_t get_dropped_windows() const { return this->dropped_windows_.load(std::memory_order_relaxed); }

 protected:
  void add_sample_(const uint8_t *top_bytes);

  std::span<LevelWindow> windows_;
  std::atomic<size_t> head_{0};  // Total windows written; only the producer changes it
  std::atomic<size_t> tail_{0};  // Total windows read; only the consumer changes it
  std::atomic<uint32_t> dropped_windows_{0};

  uint64_t sum_squared_{0};
  uint32_t peak_squared_{0};
  uint32_t window_samples_{0};
  uint32_t samples_per_window_{0};
  uint32_t window_frames_{0};
  uint32_t end_frame_{0};
  uint32_t generation_{0};

  uint8_t bytes_per_sample_{2};
  uint8_t partial_[4]{};  // Bytes of a sample split across two add() calls
  uint8_t partial_length_{0};
};

/// A speaker that passes audio unchanged to another speaker and measures its level. Each window's level is
/// published only once the output speaker reports that the window's frames were played.
class SpeakerLevel final : public Component, public speaker::Speaker {
 public:
  explicit SpeakerLevel(speaker::Speaker *output_speaker) : output_speaker_(output_speaker) {}

  void setup() override;
  void loop() override;
  void dump_config() override;

#ifdef USE_ESP32
  size_t play(const uint8_t *data, size_t length, TickType_t ticks_to_wait) override;
#endif
  size_t play(const uint8_t *data, size_t length) override;

  void start() override;
  void stop() override;
  void finish() override;
  void drain() override;

  void set_pause_state(bool pause_state) override { this->output_speaker_->set_pause_state(pause_state); }
  bool get_pause_state() const override { return this->output_speaker_->get_pause_state(); }

  bool has_buffered_data() const override { return this->output_speaker_->has_buffered_data(); }

  void set_mute_state(bool mute_state) override;
  bool get_mute_state() override { return this->output_speaker_->get_mute_state(); }

  void set_volume(float volume) override;
  float get_volume() override { return this->output_speaker_->get_volume(); }

  void set_measurement_duration(uint32_t measurement_duration_ms) {
    this->measurement_duration_ms_ = measurement_duration_ms;
  }
  /// Codegen only: storage for the windows waiting to be played, given only when a sensor is configured.
  void set_window_storage(std::span<LevelWindow> windows) { this->meter_.init(windows); }

#ifdef USE_SENSOR
  SUB_SENSOR(peak)
  SUB_SENSOR(rms)
#endif

 protected:
  bool has_unplayed_audio() const override { return !this->output_speaker_->is_played_out(); }

  /// Starts the speaker if it is stopped. Returns the stream to forward audio for, or 0 if it can't take audio yet.
  uint32_t accepting_generation_();
  /// Measures the bytes the output speaker accepted for stream ``generation`` and returns their count.
  size_t measure_(const uint8_t *data, size_t written, uint32_t generation);

  void send_command_(uint8_t command);
  void clear_command_(uint8_t commands);
  void forward_when_running_(uint8_t commands, uint8_t command);
  void start_output_();
  void enter_stopping_();
  void enter_stopped_();
  void publish_played_();
  void publish_inactive_();
  bool has_sensors_() const;

  speaker::Speaker *output_speaker_;

  LevelMeter meter_;

  audio::AudioStreamInfo started_stream_info_;  // The format the output speaker was started with

  std::atomic<uint32_t> played_frames_{0};
  std::atomic<uint32_t> generation_{0};  // Counts output starts, so audio from an earlier start is not measured
  uint32_t measurement_duration_ms_{1000};
  uint32_t state_start_ms_{0};

  std::atomic<uint8_t> commands_{0};
  std::atomic<uint8_t> accepting_{0};  // Running or idle: play() forwards and measures only then
  bool measuring_stream_{false};       // The current stream has a sample size the meter can read
  bool inactive_published_{true};      // The sensors show NAN, as nothing is playing
};

}  // namespace esphome::speaker_level
