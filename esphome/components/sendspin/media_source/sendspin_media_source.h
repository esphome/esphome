#pragma once

#include "esphome/core/defines.h"

#if defined(USE_ESP_IDF) && defined(USE_SENDSPIN_CONTROLLER) && defined(USE_SENDSPIN_PLAYER)

#include "esphome/components/sendspin/sendspin_hub.h"

#include "esphome/components/media_source/media_source.h"

#include <sendspin/player_role.h>

#include <span>

namespace esphome::sendspin_ {

/// @brief Thin adapter media source for Sendspin.
///
/// Implements PlayerRoleListener to receive audio data from the sendspin-cpp library's
/// SyncTask and bridges it to ESPHome's MediaSource output pipeline. Also forwards
/// transport commands to the hub's controller role.
class SendspinMediaSource final : public SendspinChild,
                                  public media_source::MediaSource,
                                  public sendspin::PlayerRoleListener {
 public:
  void setup() override;
  void dump_config() override;

  void set_static_delay_adjustable(bool adjustable);

  // MediaSource interface implementation
  bool play_uri(const std::string &uri) override;
  void handle_command(media_source::MediaSourceCommand command) override;
  bool can_handle(const std::string &uri) const override;
  bool has_internal_playlist() const override { return true; }

  void notify_volume_changed(float volume) override;
  void notify_mute_changed(bool is_muted) override;
  void notify_audio_played(uint32_t frames, int64_t timestamp) override;

 protected:
  // --- Sendspin PlayerRoleListener overrides ---

  /// @brief Writes decoded PCM audio, in the format it carries, to ESPHome's media source output pipeline.
  /// Called from the sync task's background thread.
  size_t on_audio_output(std::span<const uint8_t> pcm, const sendspin::AudioFormat &format,
                         uint32_t timeout_ms) override;

  /// @brief Called when a new audio stream starts (main loop thread).
  void on_stream_start() override;

  /// @brief Called when the audio stream ends (main loop thread).
  void on_stream_end() override;

  /// @brief Called when volume changes (main loop thread).
  void on_volume_changed(uint8_t volume) override;

  /// @brief Called when mute state changes (main loop thread).
  void on_mute_changed(bool muted) override;

  void check_buffer_size_();

  sendspin::PlayerRole *player_role_{nullptr};

  float cached_volume_{0.0f};

  bool cached_muted_{false};
  bool pending_start_{false};
  bool static_delay_adjustable_{true};
};

}  // namespace esphome::sendspin_

#endif
