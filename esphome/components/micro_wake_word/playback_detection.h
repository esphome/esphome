#pragma once

#ifdef USE_ESP32
#include "streaming_model.h"

namespace esphome::micro_wake_word {

class PlaybackDetection {
 public:
  enum class Result : uint8_t { RESULT_SKIP, RESULT_REJECT, RESULT_ACCEPT, RESULT_TIMEOUT };

  // The reference can catch up to the first detection even if it always trails the microphone.
  uint32_t target_ms(uint32_t now_ms) const { return this->held_.detected ? this->since_ms_ : now_ms; }

  // Time from a playback match to the detection. Negative if the match is newer than a held detection.
  int32_t age_ms(uint32_t now_ms, uint32_t matched_ms) const { return this->target_ms(now_ms) - matched_ms; }

  Result process(DetectionEvent &event, uint32_t now_ms, bool matched, bool current) {
    if (this->ignoring_) {
      this->ignoring_ = event.detected;
      return Result::RESULT_SKIP;
    }
    if (!event.detected && !this->held_.detected)
      return Result::RESULT_SKIP;
    if (matched) {
      // Suppress the rest of the echo without applying the model cooldown to the next word.
      this->ignoring_ = event.detected;
      this->held_.detected = false;
      return Result::RESULT_REJECT;
    }
    if (!current && !this->held_.detected) {
      // The microphone score and VAD can both fall before the reference arrives.
      this->held_ = event;
      this->since_ms_ = now_ms;
    } else if (this->held_.detected && event.detected && !event.blocked_by_vad) {
      // VAD can pass one block after the wake word. Keep the original reference deadline.
      this->held_.blocked_by_vad = false;
    }
    if (!current && now_ms - this->since_ms_ < HOLD_MAX_MS)
      return Result::RESULT_SKIP;
    if (this->held_.detected) {
      event = this->held_;
      this->held_.detected = false;
    }
    return current ? Result::RESULT_ACCEPT : Result::RESULT_TIMEOUT;
  }

 protected:
  static constexpr uint32_t HOLD_MAX_MS = 100;
  DetectionEvent held_{};
  uint32_t since_ms_{};
  bool ignoring_{};
};

/// A wake word and the reference model that looks for the same word in the playback.
class PlaybackTarget {
 public:
  PlaybackTarget() = default;
  PlaybackTarget(WakeWordModel *model, WakeWordModel *reference) : model_(model), reference_(reference) {
    this->reference_->disable();
  }

  WakeWordModel *get_model() const { return this->model_; }
  bool is_enabled() const { return this->model_->is_enabled(); }
  bool is_running() const { return this->reference_->is_enabled(); }

  /// @brief Runs the reference while its wake word is enabled, with the current cutoff of the wake word
  /// @return True if the reference started
  bool update();
  /// @brief Stops the reference and forgets its match and a held detection
  void stop();
  /// @brief Restarts the reference after a gap in the playback. A match stays valid.
  void restart_stream();
  /// @brief Looks for the wake word in the next features of the playback
  /// @param time_ms (uint32_t) End of the playback block that completed the features
  void process_playback(const int8_t features[PREPROCESSOR_FEATURE_SIZE], uint32_t time_ms);

  /// @brief Time from the last playback match to the microphone detection
  int32_t age_ms(uint32_t now_ms) const { return this->detection_.age_ms(now_ms, this->matched_ms_); }
  /// @brief Decides a microphone score
  /// @param checked_ms (uint32_t) The references have checked the playback up to this time
  PlaybackDetection::Result process(DetectionEvent &event, uint32_t now_ms, uint32_t checked_ms, uint32_t window_ms);

 protected:
  WakeWordModel *model_{};
  WakeWordModel *reference_{};
  uint32_t matched_ms_{};
  PlaybackDetection detection_;
  bool matched_{};
  bool above_{};
  bool failed_{};
};

}  // namespace esphome::micro_wake_word
#endif
