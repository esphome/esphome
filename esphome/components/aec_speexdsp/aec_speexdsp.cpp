#include "aec_speexdsp.h"

#if defined(USE_ESP32_VARIANT_ESP32P4) || defined(USE_ESP32_VARIANT_ESP32S3)

#include "esphome/core/log.h"

#include <algorithm>
#include <array>
#include <driver/i2s_tdm.h>
#include <esp_heap_caps.h>
#include <esp_timer.h>

namespace esphome::aec_speexdsp {

ESPHOME_LOG_TAG(TAG, "aec_speexdsp");

static constexpr size_t SAMPLE_RATE = 16000;
static constexpr size_t BLOCK_SIZE = 256;
static constexpr size_t SLOTS = 4;
static constexpr uint8_t DMA_BUFFERS = 3;
static constexpr uint16_t BEEP_SAMPLES = SAMPLE_RATE / 10;

void AECSpeexDSP::setup() {
  // Speex allocates several work arrays internally and assumes those allocations succeed.
  if (heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) < 256 * 1024) {
    ESP_LOGE(TAG, "Insufficient PSRAM for SpeexDSP");
    this->cleanup_();
    return;
  }
  esp_err_t err = this->setup_i2s_();
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "TDM setup failed: %s", esp_err_to_name(err));
  } else if (!this->speaker_.setup() ||
             hannah_aec_init(&this->aec_, BLOCK_SIZE, this->filter_length_, SAMPLE_RATE) != 0 ||
             hannah_aec_postfilter_enable(&this->aec_, 1) != 0) {
    ESP_LOGE(TAG, "Audio buffer or echo filter allocation failed");
  } else if (xTaskCreate([](void *arg) { static_cast<AECSpeexDSP *>(arg)->run_(); }, "aec", 12288, this, 5, nullptr) ==
             pdPASS) {
    return;
  } else {
    ESP_LOGE(TAG, "Could not start audio task");
  }
  this->cleanup_();
}

esp_err_t AECSpeexDSP::setup_i2s_() {
  i2s_chan_config_t channel = I2S_CHANNEL_DEFAULT_CONFIG(this->bus_->get_port(), I2S_ROLE_MASTER);
  channel.dma_desc_num = DMA_BUFFERS;
  channel.dma_frame_num = BLOCK_SIZE;
  channel.auto_clear = true;
  esp_err_t err = i2s_new_channel(&channel, &this->tx_, &this->rx_);
  const auto pins = this->bus_->get_pin_config();
  i2s_tdm_config_t config = {
      .clk_cfg = I2S_TDM_CLK_DEFAULT_CONFIG(SAMPLE_RATE),
      .slot_cfg = I2S_TDM_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO,
                                                      static_cast<i2s_tdm_slot_mask_t>(0x0F)),
      .gpio_cfg = {.mclk = pins.mclk,
                   .bclk = pins.bclk,
                   .ws = pins.ws,
                   .dout = this->dout_,
                   .din = this->din_,
                   .invert_flags = {}},
  };
  config.slot_cfg.total_slot = SLOTS;
  if (err == ESP_OK)
    err = i2s_channel_init_tdm_mode(this->tx_, &config);
  if (err == ESP_OK)
    err = i2s_channel_init_tdm_mode(this->rx_, &config);
  if (err == ESP_OK)
    err = i2s_channel_enable(this->tx_);
  if (err == ESP_OK)
    err = i2s_channel_enable(this->rx_);
  return err;
}

void AECSpeexDSP::cleanup_() {
  for (auto *handle : {this->rx_, this->tx_}) {
    if (handle != nullptr) {
      // A partially initialized channel may already be disabled.
      i2s_channel_disable(handle);
      i2s_del_channel(handle);
    }
  }
  hannah_aec_free(&this->aec_);
  this->speaker_.fail();
  this->microphone_.fail();
  this->mark_failed();
}

void AECSpeexDSP::dump_config() {
  ESP_LOGCONFIG(TAG, "SpeexDSP AEC:\n  Microphone slot: %u\n  Reference slot: %u\n  Filter length: %u samples",
                this->microphone_slot_, this->reference_slot_, this->filter_length_);
}

void AECSpeexDSP::run_() {
  std::array<int16_t, BLOCK_SIZE * SLOTS> tdm;
  std::array<int16_t, BLOCK_SIZE> mic, reference;
  while (true) {
    size_t bytes = 0;
    esp_err_t err = i2s_channel_read(this->rx_, tdm.data(), sizeof(tdm), &bytes, 100);
    if (err != ESP_OK || bytes != sizeof(tdm)) {
      ESP_LOGE(TAG, "TDM read failed: %s (%u bytes)", esp_err_to_name(err), static_cast<unsigned>(bytes));
      break;
    }
    // Both inputs come from the same ADC frame, including during the wake beep.
    for (size_t i = 0; i < BLOCK_SIZE; ++i) {
      mic[i] = tdm[i * SLOTS + this->microphone_slot_];
      reference[i] = tdm[i * SLOTS + this->reference_slot_];
    }

    const size_t frames = this->speaker_.render(tdm.data(), this->playback_gain_);
    err = i2s_channel_write(this->tx_, tdm.data(), sizeof(tdm), &bytes, 100);
    if (err != ESP_OK || bytes != sizeof(tdm)) {
      ESP_LOGE(TAG, "TDM write failed: %s (%u bytes)", esp_err_to_name(err), static_cast<unsigned>(bytes));
      break;
    }
    if (frames != 0)
      this->speaker_.notify_output(frames);

    // Keep the filter trained across microphone users and while the assistant speaks.
    if (hannah_aec_process(&this->aec_, mic.data(), reference.data(), BLOCK_SIZE) != 0 ||
        hannah_aec_postfilter(&this->aec_, mic.data(), mic.data(), BLOCK_SIZE) != 0) {
      ESP_LOGE(TAG, "Echo cancellation failed");
      break;
    }
    this->microphone_.publish(mic);
  }
  this->defer([this]() { this->cleanup_(); });
  vTaskDelete(nullptr);
}

void AECMicrophone::start() {
  if (this->failed_)
    return;
  this->listeners_++;
  this->state_ = microphone::STATE_RUNNING;
}

void AECMicrophone::stop() {
  unsigned listeners = this->listeners_.load();
  do {
    if (listeners == 0)
      return;
  } while (!this->listeners_.compare_exchange_weak(listeners, listeners - 1));
  if (listeners == 1)
    this->state_ = microphone::STATE_STOPPED;
}

void AECMicrophone::publish(std::span<int16_t> samples) {
  if (this->listeners_ != 0)
    this->publish_audio_({reinterpret_cast<uint8_t *>(samples.data()), samples.size_bytes()}, this->audio_stream_info_);
}

bool AECSpeaker::setup() {
  this->buffer_ = ring_buffer::RingBuffer::create(SAMPLE_RATE * sizeof(int16_t) / 2, sizeof(int16_t));
#ifdef USE_AUDIO_DAC
  this->notify_audio_dacs_started_();
#endif
  return this->buffer_ != nullptr;
}

void AECSpeaker::start() {
  if (!this->failed_ && this->buffer_ != nullptr)
    this->state_ = speaker::STATE_RUNNING;
}

size_t AECSpeaker::play(const uint8_t *data, size_t length, TickType_t ticks_to_wait) {
  if (this->failed_ || this->buffer_ == nullptr ||
      this->audio_stream_info_ != audio::AudioStreamInfo(16, 1, SAMPLE_RATE))
    return 0;
  const size_t written = this->buffer_->write_without_replacement(data, length, ticks_to_wait);
  if (written != 0)
    this->start();
  return written;
}

void AECSpeaker::stop() {
  LockGuard lock(this->lock_);
  if (this->buffer_ != nullptr)
    this->buffer_->reset();
  this->beep_remaining_ = 0;
  this->pending_blocks_ = 0;
  this->state_ = speaker::STATE_STOPPED;
}

void AECSpeaker::finish() {
  this->state_ = this->has_buffered_data() ? speaker::STATE_STOPPING : speaker::STATE_STOPPED;
}

bool AECSpeaker::has_buffered_data() const {
  LockGuard lock(this->lock_);
  return this->pending_blocks_ != 0 || this->beep_remaining_ != 0 ||
         (this->buffer_ != nullptr && this->buffer_->available() != 0);
}

void AECSpeaker::play_wake_beep() {
  LockGuard lock(this->lock_);
  if (this->failed_ || this->buffer_ == nullptr)
    return;
  this->beep_remaining_ = BEEP_SAMPLES;
  this->start();
}

bool AECSpeaker::is_wake_beep_active() const {
  LockGuard lock(this->lock_);
  return this->beep_remaining_ != 0;
}

size_t AECSpeaker::render(int16_t *output, float gain) {
  // One 1 kHz cycle at 16 kHz. Fade both ends over 5 ms to avoid clicks.
  static constexpr int16_t TONE[] = {0, 3135,  5793,  7568,  8192,  7568,  5793,  3135,
                                     0, -3135, -5793, -7568, -8192, -7568, -5793, -3135};
  static constexpr int FADE = SAMPLE_RATE / 200;
  std::array<int16_t, BLOCK_SIZE> pcm{};
  LockGuard lock(this->lock_);
  const size_t frames = this->buffer_->read(pcm.data(), sizeof(pcm)) / sizeof(int16_t);
  if (frames == 0 && this->beep_remaining_ == 0) {
    // Wait for the last nonempty DMA block to reach the DAC.
    if (this->pending_blocks_ > 0)
      --this->pending_blocks_;
    if (this->pending_blocks_ == 0 && this->buffer_->available() == 0)
      this->state_ = speaker::STATE_STOPPED;
    std::fill_n(output, BLOCK_SIZE * SLOTS, 0);
    return 0;
  }
  this->pending_blocks_ = DMA_BUFFERS;

  float volume = this->volume_;
#ifdef USE_AUDIO_DAC
  if (this->has_audio_dac_())
    volume = 1.0f;
#endif
  gain *= this->is_silent_() ? 0.0f : volume;

  for (size_t i = 0; i < BLOCK_SIZE; ++i) {
    int sample = pcm[i];
    if (this->beep_remaining_ > 0) {
      const int pos = BEEP_SAMPLES - this->beep_remaining_;
      const int fade = std::min({FADE, pos, this->beep_remaining_ - 1});
      sample += TONE[pos % std::size(TONE)] * fade / FADE;
      --this->beep_remaining_;
    }
    const auto value = static_cast<int16_t>(std::clamp(sample, -32768, 32767) * gain);
    output[i * SLOTS] = value;
    output[i * SLOTS + 1] = value;
    output[i * SLOTS + 2] = 0;
    output[i * SLOTS + 3] = 0;
  }
  return frames;
}

void AECSpeaker::notify_output(size_t frames) { this->audio_output_callback_.call(frames, esp_timer_get_time()); }

}  // namespace esphome::aec_speexdsp

#endif  // ESP32-P4 or ESP32-S3
