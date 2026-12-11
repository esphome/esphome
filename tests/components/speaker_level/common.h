#pragma once

#include <algorithm>
#include <cstdint>
#include <functional>
#include <limits>
#include <vector>

#include "esphome/components/speaker/speaker.h"

namespace esphome::speaker_level::testing {

// -6.02 dBFS peak and -9.03 dBFS RMS: two half-scale samples and two silent ones
inline const std::vector<int16_t> HALF_SCALE_WINDOW = {16384, -16384, 0, 0};
inline constexpr float HALF_SCALE_PEAK_DB = -6.0206f;
inline constexpr float HALF_SCALE_RMS_DB = -9.0309f;

inline std::vector<uint8_t> pcm16(const std::vector<int16_t> &samples) {
  std::vector<uint8_t> bytes;
  for (int16_t sample : samples) {
    bytes.push_back(static_cast<uint8_t>(sample & 0xFF));
    bytes.push_back(static_cast<uint8_t>((sample >> 8) & 0xFF));
  }
  return bytes;
}

// Each int16 sample widened to ``bytes_per_sample`` bytes, its low bytes filled with noise the meter must ignore
inline std::vector<uint8_t> pcm_wide(const std::vector<int16_t> &samples, size_t bytes_per_sample) {
  std::vector<uint8_t> bytes;
  for (int16_t sample : samples) {
    for (size_t i = 2; i < bytes_per_sample; ++i)
      bytes.push_back(0xA5);
    bytes.push_back(static_cast<uint8_t>(sample & 0xFF));
    bytes.push_back(static_cast<uint8_t>((sample >> 8) & 0xFF));
  }
  return bytes;
}

inline std::vector<uint8_t> repeat(const std::vector<int16_t> &samples, size_t times) {
  std::vector<int16_t> all;
  for (size_t i = 0; i < times; ++i)
    all.insert(all.end(), samples.begin(), samples.end());
  return pcm16(all);
}

class FakeSpeaker final : public speaker::Speaker {
 public:
  size_t play(const uint8_t *data, size_t length) override {
    const size_t accepted = std::min(length, this->accept_limit);
    this->received.insert(this->received.end(), data, data + accepted);
    if (this->on_play)
      this->on_play();
    return accepted;
  }
  void start() override { ++this->starts; }
  void stop() override { ++this->stops; }
  void finish() override { ++this->finishes; }
  void drain() override { ++this->drains; }
  bool has_buffered_data() const override { return this->buffered; }
  void set_pause_state(bool pause_state) override { this->paused = pause_state; }
  bool get_pause_state() const override { return this->paused; }

  void set_state(speaker::State state) { this->state_ = state; }
  void report_played(uint32_t frames, int64_t timestamp = 0) { this->audio_output_callback_(frames, timestamp); }

  std::vector<uint8_t> received;
  std::function<void()> on_play;  // Runs while play() would block, to stand in for other threads
  size_t accept_limit{std::numeric_limits<size_t>::max()};
  int starts{0};
  int stops{0};
  int finishes{0};
  int drains{0};
  bool buffered{false};
  bool paused{false};
};

}  // namespace esphome::speaker_level::testing
