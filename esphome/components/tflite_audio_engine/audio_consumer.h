#pragma once

#include <cstddef>
#include <cstdint>

namespace esphome::tflite_audio_engine {

/// Spectrogram features per slice, which is what the streaming wake word models are trained on.
static constexpr size_t FEATURE_COUNT = 40;

/// @brief What an AudioEngine feeds with feature slices, normally one model.
class AudioConsumer {
 public:
  /// On the main loop: true while waiting for the task to load.
  virtual bool is_starting() const = 0;
  /// On the task: load or unload as asked; true while the task is needed. Sets loaded after a load.
  virtual bool service(bool paused, bool *loaded) = 0;
  /// On the task: take one slice of FEATURE_COUNT features.
  virtual void process_features(const int8_t *features) = 0;
  /// On the task, once every consumer of the engine has processed the slice.
  virtual void check_detection() = 0;
  /// On the main loop, with no task running: give up listening.
  virtual void abort() = 0;

 protected:
  ~AudioConsumer() = default;
};

}  // namespace esphome::tflite_audio_engine
