#pragma once

#if defined(USE_ESP32_VARIANT_ESP32P4) || defined(USE_ESP32_VARIANT_ESP32S3)

#include "esphome/components/i2s_audio/i2s_audio.h"
#include "esphome/components/microphone/microphone.h"
#include "esphome/components/ring_buffer/ring_buffer.h"
#include "esphome/components/speaker/speaker.h"

#include <atomic>
#include <memory>
#include <freertos/queue.h>

#include "speex_dsp.h"

namespace esphome::aec_speexdsp {

class AECMicrophone final : public microphone::Microphone {
 public:
  void start() override;
  void stop() override;
  void publish(std::span<int16_t> samples);
  void fail() {
    this->failed_ = true;
    this->state_ = microphone::STATE_STOPPED;
  }

 protected:
  std::atomic<unsigned> listeners_{0};
  bool failed_{false};
};

class AECSpeaker final : public speaker::Speaker {
 public:
  bool setup();
  void fail() {
    this->failed_ = true;
    this->stop();
  }
  using speaker::Speaker::play;
  size_t play(const uint8_t *data, size_t length) override { return this->play(data, length, 0); }
  size_t play(const uint8_t *data, size_t length, TickType_t ticks_to_wait) override;
  void start() override;
  void stop() override;
  void finish() override;
  bool has_buffered_data() const override;

  void play_wake_beep();
  bool is_wake_beep_active() const;
  size_t render(int16_t *output, float gain);
  void notify_output(size_t frames, int64_t end_us);
  void reset_dma();

 protected:
  std::unique_ptr<ring_buffer::RingBuffer> buffer_;
  mutable Mutex lock_;
  std::atomic<bool> failed_{false};
  uint16_t beep_remaining_{0};
  uint8_t pending_blocks_{0};
};

class AECSpeexDSP final : public Component {
 public:
  explicit AECSpeexDSP(i2s_audio::I2SAudioComponent *bus) : bus_(bus) {}
  void setup() override;
  void dump_config() override;
  void set_data_pins(int din, int dout) {
    this->din_ = static_cast<gpio_num_t>(din);
    this->dout_ = static_cast<gpio_num_t>(dout);
  }
  void set_slots(uint8_t microphone, uint8_t reference) {
    this->microphone_slot_ = microphone;
    this->reference_slot_ = reference;
  }
  void set_dsp_config(uint16_t length, uint8_t noise, uint8_t echo, uint8_t active_echo, uint8_t agc) {
    this->dsp_config_ = {length, noise, echo, active_echo, agc};
  }
  void set_playback_gain(float gain) { this->playback_gain_ = gain; }
  AECMicrophone *get_microphone() { return &this->microphone_; }
  AECSpeaker *get_speaker() { return &this->speaker_; }
  void play_wake_beep() { this->speaker_.play_wake_beep(); }
  bool is_wake_beep_active() const { return this->speaker_.is_wake_beep_active(); }

 protected:
  esp_err_t setup_i2s_();
  static bool on_sent(i2s_chan_handle_t handle, i2s_event_data_t *event, void *context);
  static bool on_overflow(i2s_chan_handle_t handle, i2s_event_data_t *event, void *context);
  void run_();
  void cleanup_();

  i2s_audio::I2SAudioComponent *bus_;
  AECMicrophone microphone_;
  AECSpeaker speaker_;
  AecSpeexConfig dsp_config_{};
  AecSpeexState *dsp_{nullptr};
  i2s_chan_handle_t rx_{nullptr};
  i2s_chan_handle_t tx_{nullptr};
  QueueHandle_t sent_times_{nullptr};
  std::atomic<bool> tx_overflow_{false};
  gpio_num_t din_;
  gpio_num_t dout_;
  uint8_t microphone_slot_;
  uint8_t reference_slot_;
  float playback_gain_;
};

}  // namespace esphome::aec_speexdsp

#endif  // ESP32-P4 or ESP32-S3
