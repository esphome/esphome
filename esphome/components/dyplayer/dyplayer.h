#pragma once

#include "esphome/components/uart/uart.h"
#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "esphome/core/frame_reader.h"
#include "esphome/core/helpers.h"

namespace esphome::dyplayer {

enum Device : uint8_t {
  DEVICE_USB = 0,
  DEVICE_SD_CARD = 1,
  DEVICE_FLASH = 2,
};

enum EqPreset : uint8_t {
  EQ_PRESET_NORMAL = 0,
  EQ_PRESET_POP = 1,
  EQ_PRESET_ROCK = 2,
  EQ_PRESET_JAZZ = 3,
  EQ_PRESET_CLASSIC = 4,
};

enum PlayMode : uint8_t {
  PLAY_MODE_REPEAT = 0,
  PLAY_MODE_REPEAT_ONE = 1,
  PLAY_MODE_ONE_OFF = 2,
  PLAY_MODE_RANDOM = 3,
  PLAY_MODE_REPEAT_FOLDER = 4,
  PLAY_MODE_RANDOM_FOLDER = 5,
  PLAY_MODE_SEQUENCE_FOLDER = 6,
  PLAY_MODE_SEQUENCE = 7,
};

enum PlayState : uint8_t {
  PLAY_STATE_STOPPED = 0,
  PLAY_STATE_PLAYING = 1,
  PLAY_STATE_PAUSED = 2,
};

/// Driver for the UART mode of DY-SV5W, DY-SV8F, DY-SV17F, DY-HV8F and DY-HV20T audio modules.
///
/// The module never sends on its own and does not acknowledge commands, so the play state is polled. A command
/// that starts, pauses or stops playback sets the state at once; the module answers a query only after it has
/// carried out the commands before it, so the next answer confirms or corrects that state. Only one query is
/// outstanding at a time.
class DYPlayer final : public PollingComponent, public uart::UARTDevice {
 public:
  /// Longest path accepted by play_path() and interlude_path().
  static constexpr size_t MAX_PATH_LENGTH = 48;

  void setup() override;
  void loop() override;
  void update() override;
  void dump_config() override;

  void start();
  void pause();
  void stop();
  void next();
  void previous();
  void play_file(uint16_t file);
  void select_file(uint16_t file);
  /// Paths use the module's notation: upper case, "*" after each folder and instead of the ".", e.g.
  /// "/MUSIC*/00001*MP3".
  void play_path(Device device, const char *path);
  void interlude_file(Device device, uint16_t file);
  void interlude_path(Device device, const char *path);
  void stop_interlude();
  void previous_folder_first();
  void previous_folder_last();
  void set_device(Device device);
  /// Values outside 0 to 30 are limited to that range.
  void set_volume(int32_t volume);
  void volume_up();
  void volume_down();
  void set_eq(EqPreset preset);
  void set_mode(PlayMode mode);
  void set_repeat_count(uint16_t count);

  bool is_playing() const { return this->state_ == PLAY_STATE_PLAYING; }

#ifdef DYPLAYER_ON_FINISHED_PLAYBACK_COUNT
  void add_on_finished_playback_automation(Automation<> *automation) {
    this->finished_playback_automations_.add(automation);
  }
#endif

 protected:
  static constexpr uint8_t FRAME_START = 0xAA;
  // Start byte, command, data length, up to two data bytes, checksum
  static constexpr size_t MAX_RESPONSE_LENGTH = 6;
  using Frame = FrameFormat<FrameHeader<FRAME_START>, PayloadLengthU8<LengthField{.offset = 2, .trailer = 1}>>;

  void send_command_(uint8_t command, const uint8_t *data = nullptr, size_t len = 0);
  void send_uint16_(uint8_t command, uint16_t value);
  // Sends nothing and returns false if the path is too long
  bool send_path_(uint8_t command, Device device, const char *path);
  bool handle_frame_(const uint8_t *frame, size_t len);
  // The state a command leads to; it also ends the uncertainty left by an earlier command
  void set_state_(PlayState state);
  // For commands that may change the play state: a response requested before them may report the state from before
  void invalidate_response_() { this->response_outdated_ = this->awaiting_response_; }

#ifdef DYPLAYER_ON_FINISHED_PLAYBACK_COUNT
  AutomationList<DYPLAYER_ON_FINISHED_PLAYBACK_COUNT> finished_playback_automations_;
#endif
  uint32_t query_time_{0};
  LengthFrameReader<MAX_RESPONSE_LENGTH, Frame> reader_;
  // Stopped until the first answer, also when the module kept playing over a restart of the ESP
  PlayState state_{PLAY_STATE_STOPPED};
  bool awaiting_response_ : 1 {false};
  // The pending response was requested before a later command and may report the state before it
  bool response_outdated_ : 1 {false};
  // The last command stops playback or not, depending on what the module was doing; the next answer is taken as
  // the result of that command, not as playback that ended by itself
  bool state_uncertain_ : 1 {false};
};

}  // namespace esphome::dyplayer
