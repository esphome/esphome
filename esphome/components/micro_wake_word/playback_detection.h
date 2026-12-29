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

}  // namespace esphome::micro_wake_word
#endif
