#include "dyplayer.h"
#include "esphome/core/application.h"
#include "esphome/core/log.h"
#include "esphome/core/progmem.h"

#include <algorithm>
#include <cstring>

namespace esphome::dyplayer {

ESPHOME_LOG_TAG(TAG, "dyplayer");

// Start byte, command and data length precede the data; the checksum follows it
static constexpr size_t FRAME_HEADER_LENGTH = 3;
static constexpr size_t FRAME_OVERHEAD = FRAME_HEADER_LENGTH + 1;
static constexpr int32_t MAX_VOLUME = 30;
// The module answers only after it has carried out the commands before the query, which takes up to half a second
static constexpr uint32_t RESPONSE_TIMEOUT_MS = 750;

static constexpr uint8_t CMD_QUERY_PLAY_STATE = 0x01;
static constexpr uint8_t CMD_PLAY = 0x02;
static constexpr uint8_t CMD_PAUSE = 0x03;
static constexpr uint8_t CMD_STOP = 0x04;
static constexpr uint8_t CMD_PREVIOUS = 0x05;
static constexpr uint8_t CMD_NEXT = 0x06;
static constexpr uint8_t CMD_PLAY_FILE = 0x07;
static constexpr uint8_t CMD_PLAY_PATH = 0x08;
static constexpr uint8_t CMD_SET_DEVICE = 0x0B;
static constexpr uint8_t CMD_PREVIOUS_FOLDER_LAST = 0x0E;
static constexpr uint8_t CMD_PREVIOUS_FOLDER_FIRST = 0x0F;
static constexpr uint8_t CMD_STOP_INTERLUDE = 0x10;
static constexpr uint8_t CMD_SET_VOLUME = 0x13;
static constexpr uint8_t CMD_VOLUME_UP = 0x14;
static constexpr uint8_t CMD_VOLUME_DOWN = 0x15;
static constexpr uint8_t CMD_INTERLUDE_FILE = 0x16;
static constexpr uint8_t CMD_INTERLUDE_PATH = 0x17;
static constexpr uint8_t CMD_SET_MODE = 0x18;
static constexpr uint8_t CMD_SET_REPEAT_COUNT = 0x19;
static constexpr uint8_t CMD_SET_EQ = 0x1A;
static constexpr uint8_t CMD_SELECT_FILE = 0x1F;

PROGMEM_STRING_TABLE(PlayStateStrings, "stopped", "playing", "paused");

void DYPlayer::dump_config() {
  ESP_LOGCONFIG(TAG, "DY Player:");
  LOG_UPDATE_INTERVAL(this);
}

void DYPlayer::setup() {
  // An automation may have sent a query already; its answer is still to be read
  if (!this->awaiting_response_)
    this->disable_loop();
}

void DYPlayer::loop() {
  this->read_available([this](uint8_t byte) {
    this->reader_.feed(byte, [this](const uint8_t *frame, size_t len) { return this->handle_frame_(frame, len); });
  });
  if (!this->awaiting_response_ || App.get_loop_component_start_time() - this->query_time_ < RESPONSE_TIMEOUT_MS)
    return;
  // Checked here and not in update(), so that the wait ends in time with any update interval
  this->awaiting_response_ = false;
  this->response_outdated_ = false;
  this->disable_loop();
  this->status_set_warning(LOG_STR("No response to play state query"));
}

void DYPlayer::update() {
  // Only one query is outstanding at a time; loop() ends the wait
  if (this->awaiting_response_)
    return;
  // Whatever is left of an earlier response is stale by now
  this->discard_available();
  this->reader_.reset();
  this->send_command_(CMD_QUERY_PLAY_STATE);
  this->awaiting_response_ = true;
  // The same clock as in loop(), also when a callback of loop() gets here
  this->query_time_ = App.get_loop_component_start_time();
  this->enable_loop();
}

void DYPlayer::start() {
  ESP_LOGD(TAG, "Starting playback");
  this->send_command_(CMD_PLAY);
  this->set_state_(PLAY_STATE_PLAYING);
}

void DYPlayer::pause() {
  ESP_LOGD(TAG, "Pausing playback");
  this->send_command_(CMD_PAUSE);
  if (this->state_ == PLAY_STATE_PLAYING) {
    this->set_state_(PLAY_STATE_PAUSED);
  } else {
    this->invalidate_response_();
  }
}

void DYPlayer::stop() {
  ESP_LOGD(TAG, "Stopping playback");
  this->send_command_(CMD_STOP);
  this->set_state_(PLAY_STATE_STOPPED);
}

void DYPlayer::next() {
  ESP_LOGD(TAG, "Playing next file");
  this->send_command_(CMD_NEXT);
  this->set_state_(PLAY_STATE_PLAYING);
}

void DYPlayer::previous() {
  ESP_LOGD(TAG, "Playing previous file");
  this->send_command_(CMD_PREVIOUS);
  this->set_state_(PLAY_STATE_PLAYING);
}

void DYPlayer::play_file(uint16_t file) {
  ESP_LOGD(TAG, "Playing file %u", file);
  this->send_uint16_(CMD_PLAY_FILE, file);
  this->set_state_(PLAY_STATE_PLAYING);
}

void DYPlayer::select_file(uint16_t file) {
  ESP_LOGD(TAG, "Selecting file %u", file);
  this->send_uint16_(CMD_SELECT_FILE, file);
  // Stops a running playback; that is not playback that ended by itself
  this->set_state_(PLAY_STATE_STOPPED);
}

void DYPlayer::play_path(Device device, const char *path) {
  ESP_LOGD(TAG, "Playing %s on device %u", path, device);
  if (this->send_path_(CMD_PLAY_PATH, device, path))
    this->set_state_(PLAY_STATE_PLAYING);
}

void DYPlayer::interlude_file(Device device, uint16_t file) {
  ESP_LOGD(TAG, "Interlude with file %u on device %u", file, device);
  uint8_t data[3]{device};
  put_be16(data + 1, file);
  this->send_command_(CMD_INTERLUDE_FILE, data, sizeof(data));
  this->set_state_(PLAY_STATE_PLAYING);
}

void DYPlayer::interlude_path(Device device, const char *path) {
  ESP_LOGD(TAG, "Interlude with %s on device %u", path, device);
  if (this->send_path_(CMD_INTERLUDE_PATH, device, path))
    this->set_state_(PLAY_STATE_PLAYING);
}

void DYPlayer::stop_interlude() {
  ESP_LOGD(TAG, "Stopping interlude");
  this->send_command_(CMD_STOP_INTERLUDE);
  // Returns to what was interrupted, which may be silence; without an interlude it stops playback
  this->state_uncertain_ = true;
  this->invalidate_response_();
}

void DYPlayer::previous_folder_first() {
  ESP_LOGD(TAG, "Playing first file of previous folder");
  this->send_command_(CMD_PREVIOUS_FOLDER_FIRST);
  this->set_state_(PLAY_STATE_PLAYING);
}

void DYPlayer::previous_folder_last() {
  ESP_LOGD(TAG, "Playing last file of previous folder");
  this->send_command_(CMD_PREVIOUS_FOLDER_LAST);
  this->set_state_(PLAY_STATE_PLAYING);
}

void DYPlayer::set_device(Device device) {
  ESP_LOGD(TAG, "Setting device to %u", device);
  const uint8_t data = device;
  this->send_command_(CMD_SET_DEVICE, &data, 1);
  // Stops playback on a DY-SV5W. The manual also mentions playing the first file; the next answer shows that
  this->set_state_(PLAY_STATE_STOPPED);
}

void DYPlayer::set_volume(int32_t volume) {
  const uint8_t data = std::clamp<int32_t>(volume, 0, MAX_VOLUME);
  ESP_LOGD(TAG, "Setting volume to %u", data);
  this->send_command_(CMD_SET_VOLUME, &data, 1);
}

void DYPlayer::volume_up() {
  ESP_LOGD(TAG, "Increasing volume");
  this->send_command_(CMD_VOLUME_UP);
}

void DYPlayer::volume_down() {
  ESP_LOGD(TAG, "Decreasing volume");
  this->send_command_(CMD_VOLUME_DOWN);
}

void DYPlayer::set_eq(EqPreset preset) {
  ESP_LOGD(TAG, "Setting EQ to %u", preset);
  const uint8_t data = preset;
  this->send_command_(CMD_SET_EQ, &data, 1);
}

void DYPlayer::set_mode(PlayMode mode) {
  ESP_LOGD(TAG, "Setting mode to %u", mode);
  const uint8_t data = mode;
  this->send_command_(CMD_SET_MODE, &data, 1);
}

void DYPlayer::set_repeat_count(uint16_t count) {
  ESP_LOGD(TAG, "Setting repeat count to %u", count);
  this->send_uint16_(CMD_SET_REPEAT_COUNT, count);
}

void DYPlayer::send_command_(uint8_t command, const uint8_t *data, size_t len) {
  // The longest command carries a device byte and a path
  uint8_t frame[FRAME_OVERHEAD + 1 + MAX_PATH_LENGTH]{FRAME_START, command, static_cast<uint8_t>(len)};
  if (len != 0)
    memcpy(frame + FRAME_HEADER_LENGTH, data, len);
  frame[FRAME_HEADER_LENGTH + len] = sum_bytes(frame, FRAME_HEADER_LENGTH + len);

  ESP_LOGV(TAG, "Sending command 0x%02X with %u data bytes", command, static_cast<unsigned>(len));
  this->write_array(frame, FRAME_OVERHEAD + len);
}

void DYPlayer::send_uint16_(uint8_t command, uint16_t value) {
  uint8_t data[2];
  put_be16(data, value);
  this->send_command_(command, data, sizeof(data));
}

bool DYPlayer::send_path_(uint8_t command, Device device, const char *path) {
  const size_t len = strlen(path);
  if (len > MAX_PATH_LENGTH) {
    ESP_LOGW(TAG, "Path is too long");
    return false;
  }
  uint8_t data[1 + MAX_PATH_LENGTH];
  data[0] = device;
  std::copy_n(path, len, data + 1);
  this->send_command_(command, data, 1 + len);
  return true;
}

bool DYPlayer::handle_frame_(const uint8_t *frame, size_t len) {
  if (sum_bytes(frame, len - 1) != frame[len - 1]) {
    ESP_LOGW(TAG, "Invalid response checksum");
    return false;
  }
  const uint8_t command = frame[1];
  if (command != CMD_QUERY_PLAY_STATE || len != FRAME_OVERHEAD + 1 || frame[FRAME_HEADER_LENGTH] > PLAY_STATE_PAUSED) {
    ESP_LOGW(TAG, "Unexpected response to command 0x%02X", command);
    return true;
  }
  // Clearing the warning logs, which may run an automation that sends a command. The response still counts as
  // pending then, so that command marks it as outdated.
  this->status_clear_warning();
  this->awaiting_response_ = false;
  this->disable_loop();
  if (this->response_outdated_) {
    this->response_outdated_ = false;
    return true;
  }

  const auto state = static_cast<PlayState>(frame[FRAME_HEADER_LENGTH]);
  [[maybe_unused]] const bool finished =
      !this->state_uncertain_ && this->state_ == PLAY_STATE_PLAYING && state == PLAY_STATE_STOPPED;
  this->state_uncertain_ = false;
  if (state == this->state_)
    return true;
  this->state_ = state;
  ESP_LOGD(TAG, "Play state: %s", LOG_STR_ARG(PlayStateStrings::get_log_str(state)));
#ifdef DYPLAYER_ON_FINISHED_PLAYBACK_COUNT
  if (finished)
    this->finished_playback_automations_.trigger();
#endif
  return true;
}

void DYPlayer::set_state_(PlayState state) {
  this->state_ = state;
  this->state_uncertain_ = false;
  this->invalidate_response_();
}

}  // namespace esphome::dyplayer
