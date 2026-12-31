#pragma once

#ifdef USE_ESP32

#include "esphome/components/microphone/microphone.h"
#include "esphome/components/speaker/speaker.h"
#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/core/helpers.h"
#include "esphome/core/static_task.h"

#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>

namespace esphome::loopback {

class LoopbackMicrophone final : public microphone::Microphone {
 public:
  explicit LoopbackMicrophone(uint32_t rate) { this->audio_stream_info_ = audio::AudioStreamInfo(16, 1, rate); }
  void start() override {
    ++this->listeners_;
    this->state_ = microphone::STATE_RUNNING;
  }
  void stop() override {
    if (this->listeners_ == 0)
      return;
    if (--this->listeners_ == 0)
      this->state_ = microphone::STATE_STOPPED;
  }
  bool has_listeners() const { return this->listeners_ != 0; }
  void publish(int16_t *data, size_t frames, int64_t time) {
    if (this->has_listeners())
      this->publish_audio_({reinterpret_cast<uint8_t *>(data), frames * 2}, this->audio_stream_info_, time);
  }

 protected:
  std::atomic<unsigned> listeners_{};
};

class LoopbackSpeaker : public Component, public speaker::Speaker {
 public:
  LoopbackSpeaker(speaker::Speaker *output, LoopbackMicrophone *mic, uint32_t rate)
      : output_(output), mic_(mic), rate_(rate) {}
  /// Adds another loopback's playback to this one's microphone. The other one runs no microphone task.
  SLOT_LIST_REQUIRES(LOOPBACK_MERGED_COUNT)
  void add_merged(LoopbackSpeaker *other) {
    other->merged_into_ = this;
    this->merged_.push_back(other);
  }
  /// For a microphone at 1/factor of the playback rate.
  void set_decimation(uint8_t factor) { this->decimation_ = factor; }
  void setup() override;
  void loop() override;
  size_t play(const uint8_t *data, size_t length) override { return this->play(data, length, 0); }
  size_t play(const uint8_t *data, size_t length, TickType_t wait) override;
  void start() override;
  void stop() override {
    this->restart_pending_ = 0;
    this->output_->stop();
  }
  void drain() override {
    this->restart_pending_ = 0;
    this->output_->drain();
  }
  void finish() override {
    this->restart_pending_ = 0;
    this->output_->finish();
  }
  void set_pause_state(bool paused) override { this->output_->set_pause_state(paused); }
  bool get_pause_state() const override { return this->output_->get_pause_state(); }
  bool has_buffered_data() const override { return this->output_->has_buffered_data(); }
  void set_volume(float volume) override { this->output_->set_volume(volume); }
  float get_volume() override { return this->output_->get_volume(); }
  void set_mute_state(bool mute) override { this->output_->set_mute_state(mute); }
  bool get_mute_state() override { return this->output_->get_mute_state(); }
  void set_task_stack_in_psram(bool task_stack_in_psram) { this->task_stack_in_psram_ = task_stack_in_psram; }

 protected:
  bool has_unplayed_audio() const override { return !this->output_->is_played_out() && !this->output_->is_stopped(); }
  struct Played {
    int64_t end_us;
    uint32_t offset;
    uint32_t frames;
    uint8_t width;
    uint8_t channels;
    // Output volume when the frames played (0 to GAIN_UNITY, 0 when muted), so a later change does not apply to them.
    uint16_t gain;
  };
  static void microphone_task(void *arg);
  /// Averages groups of decimation_ frames in place and returns the frame count left.
  int decimate_(int16_t *mono, int count) const;
  /// Renders this loopback and the merged ones into one block of the microphone and returns its frame count.
  int render_block_(int16_t *mono, int32_t *sum, uint16_t *peak, int count, int64_t start_us);
  /// Adds this loopback's playback, weighted by its output gain, to sum. Raises peak to the largest gain used in each
  /// frame. Skips decoding when the microphone has no listeners.
  void render_(int32_t *sum, uint16_t *peak, int count, int64_t start_us, bool listening);
  void on_played_(uint32_t frames, int64_t end_us);
  bool sync_stream_();
  void apply_stream_();
  void release_reference_();
  /// Copies data into the history before the output sees it. Returns how many bytes may be played.
  size_t stage_(const uint8_t *data, size_t length);
  static constexpr uint32_t RING_SIZE = 131072;
  static constexpr size_t PLAYED_QUEUE_LENGTH = 64;
  // Up to 4 outputs of 32767 at this gain still fit into the int32_t sum.
  static constexpr uint16_t GAIN_UNITY = 4096;
  speaker::Speaker *output_;
  LoopbackMicrophone *mic_;
  [[no_unique_address]] SlotList<LoopbackSpeaker *, LOOPBACK_MERGED_COUNT> merged_;
  const uint32_t rate_;
  RAMUniquePtr<uint8_t[]> ring_;
  Mutex mutex_;
  StaticTask microphone_task_;
  RAMUniquePtr<uint8_t[]> played_storage_;
  StaticQueue_t played_queue_buffer_;
  QueueHandle_t played_queue_{};
  uint32_t committed_{};
  uint32_t played_{};
  std::atomic<uint8_t> restart_pending_{};
  uint8_t width_{};
  uint8_t channels_{};
  bool rate_matches_{};
  /// The loopback whose microphone task renders this one, or null.
  LoopbackSpeaker *merged_into_{};
  uint8_t decimation_{1};
  bool task_stack_in_psram_{};
  // Set once setup() succeeded. The task of the loopback this one was merged into can start rendering before.
  std::atomic<uint8_t> ready_{};
  std::atomic<uint16_t> gain_{GAIN_UNITY};
  std::atomic<uint32_t> lost_{};
#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_DEBUG
  uint32_t partial_writes_{};
  uint32_t zero_writes_{};
  uint32_t last_write_ms_{};
  uint32_t max_lead_{};
  uint32_t throttled_writes_{};
  bool report_pending_{};
#endif
};

}  // namespace esphome::loopback

#endif  // USE_ESP32
