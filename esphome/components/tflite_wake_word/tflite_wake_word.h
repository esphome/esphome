#pragma once

#include "esphome/core/defines.h"

// ESP_PLATFORM: host builds define the runtime but not the audio frontend that tflite_audio needs.
#if defined(USE_TFLITE_MICRO_HELPER) && defined(ESP_PLATFORM)

#include "esphome/components/tflite_audio/tflite_audio.h"
#include "esphome/components/tflite_audio_engine/audio_engine.h"

#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/core/preferences.h"
#include "esphome/core/string_ref.h"

#include <string>
#include <vector>

namespace esphome::tflite_wake_word {

class WakeWordModel {
 public:
  /// id and wake_word are referenced, not copied. internal_only models are unlisted and not saved.
  WakeWordModel(const char *id, tflite_audio::TFLiteAudio *detector, const char *wake_word, bool default_enabled,
                bool internal_only);

  const StringRef &get_id() const { return this->id_; }
  const StringRef &get_wake_word() const { return this->wake_word_; }

  /// Both save the state to flash.
  void enable();
  void disable();
  bool is_enabled() const { return this->enabled_; }

  bool get_internal_only() const { return this->internal_only_; }

  /// Quantized, 0-255
  uint8_t get_probability_cutoff() const { return this->detector_->get_probability_cutoff(); }
  void set_probability_cutoff(uint8_t cutoff) { this->detector_->set_probability_cutoff(cutoff); }

  tflite_audio::TFLiteAudio *get_detector() const { return this->detector_; }

 protected:
  friend class TFLiteWakeWord;

  tflite_audio::TFLiteAudio *detector_;
  StringRef id_;
  StringRef wake_word_;
  ESPPreferenceObject pref_;
  bool enabled_;
  bool internal_only_;
  bool listening_{false};  // what was last asked of the detector
};

class TFLiteWakeWord final : public Component {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::AFTER_CONNECTION; }

  void start();
  void stop();

  /// True from start() until every detector has stopped.
  bool is_running() const;

  void set_stop_after_detection(bool stop_after_detection) { this->stop_after_detection_ = stop_after_detection; }

  void set_on_wake_word_detected(void (*callback)(const StringRef &)) { this->on_wake_word_detected_ = callback; }

  void set_engine(tflite_audio_engine::AudioEngine *engine) { this->engine_ = engine; }
  /// Call once, before adding the models.
  void init_wake_word_models(size_t count) { this->wake_word_models_.init(count); }
  void add_wake_word_model(WakeWordModel *model) { this->wake_word_models_.push_back(model); }
  void set_vad_model(tflite_audio::TFLiteAudio *vad_model) { this->vad_model_ = vad_model; }

  /// The wake words that are not internal, to list or to enable and disable from a lambda.
  std::vector<WakeWordModel *> get_wake_words();

 protected:
  void sync_detectors_();
  void on_detection_(WakeWordModel *model);

  void (*on_wake_word_detected_)(const StringRef &){nullptr};
  FixedVector<WakeWordModel *> wake_word_models_;
  tflite_audio::TFLiteAudio *vad_model_{nullptr};
  tflite_audio_engine::AudioEngine *engine_{nullptr};
  bool vad_listening_{false};

  bool want_running_{false};
  bool stop_after_detection_{true};
};

}  // namespace esphome::tflite_wake_word

#endif  // USE_TFLITE_MICRO_HELPER && ESP_PLATFORM
