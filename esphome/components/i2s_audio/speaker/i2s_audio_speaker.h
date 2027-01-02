#pragma once

#ifdef USE_ESP32

#include "../i2s_audio.h"
#include "write_gate.h"

#include <freertos/event_groups.h>
#include <freertos/queue.h>
#include <freertos/FreeRTOS.h>

#include <atomic>

#include "esphome/components/audio/audio.h"
#include "esphome/components/ring_buffer/ring_buffer.h"
#include "esphome/components/speaker/speaker.h"

#include "esphome/core/component.h"
#include "esphome/core/gpio.h"
#include "esphome/core/helpers.h"

#include <gain.h>  // esp-audio-libs

namespace esphome::audio {
class RingBufferAudioSource;
}  // namespace esphome::audio

namespace esphome::i2s_audio {

// Shared constants used by both standard and SPDIF speaker implementations
static constexpr size_t TASK_STACK_SIZE = 4096;
static constexpr ssize_t TASK_PRIORITY = 19;

enum SpeakerEventGroupBits : uint32_t {
  COMMAND_START = (1 << 0),            // indicates loop should start speaker task
  COMMAND_STOP = (1 << 1),             // stops the speaker task
  COMMAND_STOP_GRACEFULLY = (1 << 2),  // Stops the speaker task once all data has been written

  TASK_STARTING = (1 << 10),
  TASK_RUNNING = (1 << 11),
  TASK_STOPPING = (1 << 12),
  TASK_STOPPED = (1 << 13),
  TASK_IDLE = (1 << 14),  // set while nothing is left to play

  ERR_ESP_NO_MEM = (1 << 19),

  ALL_BITS = 0x00FFFFFF,  // All valid FreeRTOS event group bits
};

/// @brief Abstract base class for I2S audio speaker implementations.
/// Provides shared infrastructure (event groups, ring buffer, volume control, task lifecycle)
/// for derived standard I2S and SPDIF speaker classes.
class I2SAudioSpeakerBase : public I2SAudioOut, public speaker::Speaker, public Component {
 public:
  float get_setup_priority() const override { return esphome::setup_priority::PROCESSOR; }

  void setup() override;
  void dump_config() override;
  void loop() override;

  void set_buffer_duration(uint32_t buffer_duration_ms) { this->buffer_duration_ms_ = buffer_duration_ms; }
  void set_timeout(uint32_t ms) { this->timeout_ = ms; }
  void set_keep_alive(bool keep_alive) { this->keep_alive_ = keep_alive; }
  void set_drain_keeps_running(bool drain_keeps_running) { this->drain_keeps_running_ = drain_keeps_running; }
  void set_dout_pin(uint8_t pin) { this->dout_pin_ = (gpio_num_t) pin; }

  /// @brief Get the I2S TX channel handle
  i2s_chan_handle_t get_tx_handle() const { return this->tx_handle_; }

  void start() override;
  void stop() override;
  void finish() override;
  /// @brief Goes idle when set up to stay running, otherwise finishes.
  void drain() override;

  void set_pause_state(bool pause_state) override { this->pause_state_ = pause_state; }
  bool get_pause_state() const override { return this->pause_state_; }

  /// @brief Plays the provided audio data.
  /// Starts the speaker task, if necessary. Writes the audio data to the ring buffer.
  /// @param data Audio data in the format set by the parent speaker classes ``set_audio_stream_info`` method.
  /// @param length The length of the audio data in bytes.
  /// @param ticks_to_wait The FreeRTOS ticks to wait before writing as much data as possible to the ring buffer.
  /// @return The number of bytes that were actually written to the ring buffer.
  size_t play(const uint8_t *data, size_t length, TickType_t ticks_to_wait) override = 0;
  size_t play(const uint8_t *data, size_t length) override { return play(data, length, 0); }

  bool has_buffered_data() const override;

  /// @brief Sets the volume of the speaker. Uses the speaker's configured audio dac component. If unavailable, it is
  /// implemented as a software volume control. Overrides the default setter to convert the volume to a dB target for
  /// the gain ramp.
  /// @param volume between 0.0 and 1.0
  void set_volume(float volume) override;

  /// @brief Mutes or unmutes the speaker. Uses the speaker's configured audio dac component. If unavailable, it is
  /// implemented as a software volume control. Overrides the default setter to post the mute state to the gain ramp.
  /// @param mute_state true for muting, false for unmuting
  void set_mute_state(bool mute_state) override;

 protected:
  bool has_unplayed_audio() const override;

  /// @brief Posts the ramp target derived from the current volume and mute state. No-op when an audio dac owns
  /// volume. Main loop only.
  /// @param rate_samples Samples the ramp takes per dB of change; 0 adopts the target at once
  void post_software_gain_(uint32_t rate_samples);

  /// @brief FreeRTOS task entry point. Casts params to I2SAudioSpeakerBase and calls run_speaker_task_().
  /// @param params I2SAudioSpeakerBase component pointer
  static void speaker_task(void *params);

  /// @brief The main speaker task loop. Implemented by derived classes for mode-specific behavior.
  virtual void run_speaker_task() = 0;

  /// @brief Sends a stop command to the speaker task via ``event_group_``.
  /// @param wait_on_empty If false, sends the COMMAND_STOP signal. If true, sends the COMMAND_STOP_GRACEFULLY signal.
  void stop_(bool wait_on_empty);

  /// @brief Callback function used to send playback timestamps to the speaker task.
  /// @param handle (i2s_chan_handle_t)
  /// @param event (i2s_event_data_t)
  /// @param user_ctx (void*) User context pointer that the callback accesses
  /// @return True if a higher priority task was interrupted
  static bool i2s_on_sent_cb(i2s_chan_handle_t handle, i2s_event_data_t *event, void *user_ctx);

  /// @brief Starts the ESP32 I2S driver. Implemented by derived classes for mode-specific configuration.
  /// @param audio_stream_info Stream information for the I2S driver.
  /// @return ESP_OK if successful, or an error code
  virtual esp_err_t start_i2s_driver(audio::AudioStreamInfo &audio_stream_info) = 0;

  /// @brief Shared I2S channel allocation, initialization, and event queue setup.
  /// Called by derived start_i2s_driver_() implementations after building mode-specific configs.
  /// @param chan_cfg I2S channel configuration
  /// @param std_cfg I2S standard mode configuration (clock, slot, GPIO)
  /// @param event_queue_size Size of the event queue
  /// @return ESP_OK if successful, or an error code. On failure, cleans up channel and unlocks parent.
  esp_err_t init_i2s_channel_(const i2s_chan_config_t &chan_cfg, const i2s_std_config_t &std_cfg,
                              size_t event_queue_size);

  /// @brief Creates the lockstep queues unless they exist already.
  /// @param event_queue_size Size of each queue
  /// @return ESP_OK if successful, or ESP_ERR_NO_MEM
  esp_err_t prepare_event_queues_(size_t event_queue_size);

#ifdef USE_I2S_AUDIO_FULL_DUPLEX
  /// @brief Takes the TX channel of the parent's full duplex pair and prepares the event queues.
  /// @param event_queue_size Size of the event queue
  /// @return ESP_OK if successful, or an error code. On failure, hands the channel back to the parent.
  esp_err_t acquire_full_duplex_channel_(size_t event_queue_size);
#endif

  /// @brief Stops the I2S driver and unlocks the I2S port; keep_channel leaves the disabled channel allocated
  void stop_i2s_driver_(bool keep_channel);

  /// @brief Detaches dout from the I2S signal and drives it low
  void park_dout_pin_();

  /// @brief Deletes the I2S channel and parks dout; the caller holds the bus lock
  void delete_channel_();

  /// @brief Called in loop() when the task has stopped. Override for mode-specific cleanup.
  virtual void on_task_stopped() {}

  /// @brief Rebuilds the lockstep queues in place: disables the channel, credits every in-flight real frame as
  /// played now, empties both queues, preloads silence through ``preload`` and re-enables the channel. Speaker
  /// task only.
  /// @param extra_frames Real frames the caller consumed that never reached a write record
  /// @param preload Callable returning true once every DMA descriptor holds silence with a matching record
  /// @return false if the preload or the channel enable failed; the caller should restart the task
  template<typename F> bool resync_lockstep_(uint32_t extra_frames, F &&preload) {
    this->drain_lockstep_(extra_frames);
    return preload() && (i2s_channel_enable(this->tx_handle_) == ESP_OK);
  }

  /// @brief Disables the channel, then credit_unplayed_().
  void drain_lockstep_(uint32_t extra_frames);
  /// @brief Credits ``extra_frames`` plus every real frame still recorded as in flight as played now, and empties
  /// both lockstep queues, so a mixer stops waiting for audio that will not play. Speaker task only.
  void credit_unplayed_(uint32_t extra_frames);

  /// @brief Takes and logs a lockstep error the ISR raised. Speaker task only.
  /// @return Whether the lockstep needs a resync
  bool take_lockstep_error_();

  /// @brief Clears the lockstep errors. Only while the channel is disabled.
  void clear_lockstep_errors_() {
    this->dropped_event_.store(0, std::memory_order_relaxed);
    this->late_buffer_.store(0, std::memory_order_relaxed);
  }

  /// @brief Clears TASK_IDLE if audio is waiting or the speaker is paused. Speaker task only; while it returns true,
  /// do not wait on the source, or is_played_out() can miss audio in flight.
  /// @return Whether the task is still idle
  bool leave_idle_if_needed_(uint32_t event_group_bits, const audio::RingBufferAudioSource &audio_source);

  /// @brief Sets TASK_IDLE once no real audio is queued for DMA and the source is empty. Speaker task only.
  void enter_idle_if_drained_(uint32_t pending_real_dma_buffers, const audio::RingBufferAudioSource &audio_source);

  /// @brief Closes play() unless a write is running or audio is still buffered; checked after the close, so a
  /// write that started before it is counted. Speaker task only.
  /// @return Whether the task may stop
  bool close_if_drained_(const audio::RingBufferAudioSource &audio_source);

  /// @brief Apply software volume control by running the samples through the gain ramp. Called from the
  /// speaker task only.
  /// @param data Pointer to audio sample data (modified in place)
  /// @param bytes_read Number of bytes of audio data
  void apply_software_volume_(uint8_t *data, size_t bytes_read);

  /// @brief Whether 16-bit mono samples in this format need the ESP32 (non-variant) pair swap.
  static bool esp32_mono_swap_needed(const audio::AudioStreamInfo &stream_info);
  /// @brief Whether the output is 16-bit mono on the original ESP32, which sends each pair of samples swapped.
  bool esp32_mono_swap_needed_() const { return esp32_mono_swap_needed(this->output_stream_info_); }

  /// @brief Swap adjacent 16-bit mono samples for ESP32 (non-variant) hardware quirk.
  /// Only applies when esp32_mono_swap_needed_() is true. `data` must start on a DMA word and hold whole pairs.
  /// @param data Pointer to audio sample data (modified in place)
  /// @param bytes_read Number of bytes of audio data
  void swap_esp32_mono_samples_(uint8_t *data, size_t bytes_read);

  TaskHandle_t speaker_task_handle_{nullptr};
  EventGroupHandle_t event_group_{nullptr};

  // Lockstepped DMA buffer queues: i2s_event is outgoing, write_records is incoming
  QueueHandle_t i2s_event_queue_{nullptr};
  QueueHandle_t write_records_queue_{nullptr};

  /// The speaker task sets the ring buffer while play() and has_buffered_data() lock it from other tasks
  std::shared_ptr<ring_buffer::RingBuffer> lock_ring_buffer_() const;
  void set_ring_buffer_(const std::shared_ptr<ring_buffer::RingBuffer> &ring_buffer);

  std::weak_ptr<ring_buffer::RingBuffer> audio_ring_buffer_;

  uint32_t buffer_duration_ms_;

  optional<uint32_t> timeout_;

  // A format start_i2s_driver() refused. Those checks compare against fixed settings, so it can never start.
  optional<audio::AudioStreamInfo> rejected_stream_info_;

  bool pause_state_{false};
  bool keep_alive_{false};
  bool drain_keeps_running_{false};
  // Lockstep errors the ISR raises for the speaker task: a completion event dropped from a full queue, and a buffer
  // the DMA started before it was written
  std::atomic<uint8_t> dropped_event_{0};
  std::atomic<uint8_t> late_buffer_{0};
  // play() writes only through this, so the task never stops on its timeout with audio it accepted
  WriteGate write_gate_;

  // Smooths software gain changes. The main loop posts targets, the speaker task processes;
  // GainRamp's mailbox makes that safe. The main loop is the only poster.
  esp_audio_libs::gain::GainRamp gain_ramp_;

  audio::AudioStreamInfo current_stream_info_;  // Format of the audio in the ring buffer (the I2S input)
  // Format actually clocked out of the I2S peripheral. Same channel count and sample rate as
  // current_stream_info_, but the bits per sample may be converted to the speaker's configured slot bit width.
  // Set by start_i2s_driver before the speaker task starts.
  audio::AudioStreamInfo output_stream_info_;

  gpio_num_t dout_pin_;
  i2s_chan_handle_t tx_handle_{nullptr};
};

}  // namespace esphome::i2s_audio

#endif  // USE_ESP32
