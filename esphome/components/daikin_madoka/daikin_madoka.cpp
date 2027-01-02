#include "daikin_madoka.h"

#include <optional>
#include <cstdio>
#include <algorithm>
#include <cinttypes>
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#ifdef USE_ESP32

namespace esphome::daikin_madoka {

using namespace esphome::climate;

ESPHOME_LOG_TAG(TAG, "daikin_madoka");

static constexpr uint16_t CMD_GET_SETTING_STATUS = 0x0020;
static constexpr uint16_t CMD_SET_SETTING_STATUS = 0x4020;
static constexpr uint16_t CMD_GET_OPERATION_MODE = 0x0030;
static constexpr uint16_t CMD_SET_OPERATION_MODE = 0x4030;
static constexpr uint16_t CMD_GET_SETPOINT = 0x0040;
static constexpr uint16_t CMD_SET_SETPOINT = 0x4040;
static constexpr uint16_t CMD_GET_FAN_SPEED = 0x0050;
static constexpr uint16_t CMD_SET_FAN_SPEED = 0x4050;
static constexpr uint16_t CMD_GET_SENSOR_INFORMATION = 0x0110;
static constexpr uint16_t CMD_SET_FLAG = 0x4000;

#ifdef USE_DAIKIN_MADOKA_CONTROLS
static constexpr uint16_t CMD_SET_DISPLAY = 0x4302;
static constexpr uint16_t CMD_RESET_FILTER = 0x4220;
static constexpr uint16_t CMD_DISPLAY = 0x0302;
static constexpr uint16_t CMD_MAINTENANCE = 0x0100;
#endif

// Indexed by the device's operation mode byte
static constexpr std::array<ClimateMode, 5> DEVICE_MODES{CLIMATE_MODE_FAN_ONLY, CLIMATE_MODE_DRY,
                                                         CLIMATE_MODE_HEAT_COOL, CLIMATE_MODE_COOL, CLIMATE_MODE_HEAT};
static constexpr uint8_t DEVICE_MODE_HEAT = 4;
// Publishes the parsed state when the poll's last reply, SENSOR_INFORMATION, does not arrive
static constexpr uint32_t PUBLISH_DELAY_MS = 800;
static constexpr uint32_t POST_MODE_READ_DELAY_MS = 2000;

void DaikinMadoka::dump_config() { LOG_CLIMATE(TAG, "Daikin Madoka Climate Controller", this); }

// Replies arrive in order, so the last one, SENSOR_INFORMATION, ends the poll and publishes at once
static constexpr std::array<uint16_t, 5> POLL_CMDS{CMD_GET_SETTING_STATUS, CMD_GET_OPERATION_MODE, CMD_GET_SETPOINT,
                                                   CMD_GET_FAN_SPEED, CMD_GET_SENSOR_INFORMATION};
static constexpr std::array<uint8_t, 2> NO_ARGS{0x00, 0x00};

static uint32_t get_command_cooldown(uint16_t cmd) {
  switch (cmd) {
    case CMD_GET_SETTING_STATUS:
    case CMD_GET_OPERATION_MODE:
    case CMD_GET_SETPOINT:
    case CMD_GET_FAN_SPEED:
    case CMD_GET_SENSOR_INFORMATION:
      return 50;
    case CMD_SET_SETTING_STATUS:
      return 200;
    case CMD_SET_OPERATION_MODE:
      return 600;
    case CMD_SET_SETPOINT:
      return 400;
    case CMD_SET_FAN_SPEED:
      return 200;
    default:
      return 100;
  }
}

void DaikinMadoka::control(const ClimateCall &call) {
  if (this->node_state != espbt::ClientState::ESTABLISHED) {
#ifdef USE_DAIKIN_MADOKA_CONTROLS
    if ((call.get_target_temperature_low() || call.get_target_temperature_high()) &&
        this->command_status_text_sensor_ && !this->command_type_)
      this->command_status_text_sensor_->publish_state("Rejected (Temperature)");
#endif
    this->publish_state();  // Update state to reflect that the device is disconnected
    return;
  }

  auto mode_opt = call.get_mode();
  if (mode_opt.has_value()) {
    const ClimateMode mode = mode_opt.value();
    if (mode == CLIMATE_MODE_OFF) {
      this->enqueue_query_(CMD_SET_SETTING_STATUS, std::array<uint8_t, 3>{0x20, 0x01, 0});
    } else {
      const auto *it = std::find(DEVICE_MODES.begin(), DEVICE_MODES.end(), mode);
      if (it == DEVICE_MODES.end()) {
        ESP_LOGW(TAG, "Unsupported mode: %d", mode);
      } else {
        const auto device_mode = static_cast<uint8_t>(it - DEVICE_MODES.begin());
        this->enqueue_query_(CMD_SET_OPERATION_MODE, std::array<uint8_t, 3>{0x20, 0x01, device_mode});
        this->enqueue_query_(CMD_SET_SETTING_STATUS, std::array<uint8_t, 3>{0x20, 0x01, 1});
      }
    }
  }
  QueryArgs setpoint_args;
  if (auto high = call.get_target_temperature_high(); high.has_value()) {
    append_setpoint(setpoint_args, 0x20, *high);
  }
  if (auto low = call.get_target_temperature_low(); low.has_value()) {
    append_setpoint(setpoint_args, 0x21, *low);
  }
  if (!setpoint_args.empty()) {
    this->enqueue_query_(CMD_SET_SETPOINT, setpoint_args);
  }
  auto fan_mode_opt = call.get_fan_mode();
  if (fan_mode_opt.has_value()) {
    uint8_t fan_mode = fan_mode_opt.value();
    uint8_t fan_mode_out = 255;
    switch (fan_mode) {
      case climate::CLIMATE_FAN_AUTO:
        fan_mode_out = 0;
        break;
      case climate::CLIMATE_FAN_LOW:
        fan_mode_out = 1;
        break;
      case climate::CLIMATE_FAN_MEDIUM:
        fan_mode_out = 3;
        break;
      case climate::CLIMATE_FAN_HIGH:
        fan_mode_out = 5;
        break;
      default:
        ESP_LOGW(TAG, "Unsupported fan mode: %d", fan_mode);
        break;
    }
    if (fan_mode_out != 255) {
      // Sets the cooling (0x20) and heating (0x21) fan speeds together
      this->enqueue_query_(CMD_SET_FAN_SPEED,
                           std::array<uint8_t, 6>{0x20, 0x01, fan_mode_out, 0x21, 0x01, fan_mode_out});
    }
  }
  this->update();
}

void DaikinMadoka::fail_connection_(const LogString *reason) {
  ESP_LOGW(TAG, "[%s] %s, disconnecting", this->parent_->address_str(), LOG_STR_ARG(reason));
  this->status_set_warning(reason);
  this->parent_->disconnect();
}

void DaikinMadoka::gap_event_handler(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t *param) {
  switch (event) {
    case ESP_GAP_BLE_NC_REQ_EVT:
      if (!this->parent()->check_addr(param->ble_security.key_notif.bd_addr))
        return;
      this->parent()->check_err(esp_ble_confirm_reply(param->ble_security.key_notif.bd_addr, true),
                                "esp_ble_confirm_reply");
      ESP_LOGI(TAG, "ESP_GAP_BLE_NC_REQ_EVT, the passkey Notify number: %06" PRIu32,
               param->ble_security.key_notif.passkey);
      break;
    case ESP_GAP_BLE_AUTH_CMPL_EVT: {
      if (!this->parent()->check_addr(param->ble_security.auth_cmpl.bd_addr))
        return;
      if (!param->ble_security.auth_cmpl.success) {
        ESP_LOGW(TAG, "Authentication failed, reason: 0x%x", param->ble_security.auth_cmpl.fail_reason);
        this->fail_connection_(LOG_STR("Pairing failed"));
        break;
      }
#ifdef USE_DAIKIN_MADOKA_CONTROLS
      // A new authentication can arrive without a prior disconnect event. Never reuse
      // a maintenance flag or a proposed fan correction across sessions.
      if (this->wwr_handle_ != 0)
        this->clear_controls_();
#endif
      this->notify_handle_ = this->parent_->find_char_handle(MADOKA_SERVICE_UUID, NOTIFY_CHARACTERISTIC_UUID);
      this->wwr_handle_ = this->parent_->find_char_handle(MADOKA_SERVICE_UUID, WWR_CHARACTERISTIC_UUID);
      if (this->notify_handle_ == 0 || this->wwr_handle_ == 0) {
        this->fail_connection_(LOG_STR("Madoka control service not found"));
        break;
      }

      if (this->parent_->register_for_notify(this->notify_handle_) != ESP_OK) {
        this->fail_connection_(LOG_STR("Notify registration failed"));
      }
      break;
    }
    default:
      break;
  }
}

void DaikinMadoka::gattc_event_handler(esp_gattc_cb_event_t event, esp_gatt_if_t gattc_if,
                                       esp_ble_gattc_cb_param_t *param) {
  switch (event) {
#ifdef USE_DAIKIN_MADOKA_CONTROLS
    case ESP_GATTC_CLOSE_EVT:
      this->wwr_handle_ = this->notify_handle_ = 0;
      this->clear_controls_();
      break;
#endif
    case ESP_GATTC_DISCONNECT_EVT: {
#ifdef USE_DAIKIN_MADOKA_CONTROLS
      this->clear_controls_();
#endif
      this->cancel_timeout(POST_MODE_READ_TIMEOUT_ID);
      this->notify_handle_ = 0;
      this->wwr_handle_ = 0;

      this->current_temperature = NAN;
      this->target_temperature_high = NAN;
      this->target_temperature_low = NAN;
      this->mode = climate::CLIMATE_MODE_OFF;
      this->fan_mode.reset();
      this->publish_state();

      this->assembler_.reset();
      this->cancel_timeout(QUERY_TIMEOUT_ID);
      this->cancel_timeout(PUBLISH_TIMEOUT_ID);
      this->query_cooldown_ = false;
      this->query_queue_.clear();
      this->poll_pending_ = false;
      this->get_in_flight_ = false;
      break;
    }
    case ESP_GATTC_WRITE_DESCR_EVT:
      // The only descriptor written is the notification one, so polls get no replies without it
      if (param->write.status != ESP_GATT_OK) {
        ESP_LOGE(TAG, "Failed writing the notification descriptor, status = 0x%x", param->write.status);
        this->fail_connection_(LOG_STR("Notification descriptor write failed"));
      }
      break;
    case ESP_GATTC_SEARCH_CMPL_EVT: {
      if (esp_ble_set_encryption(this->parent_->get_remote_bda(), ESP_BLE_SEC_ENCRYPT_MITM) != ESP_OK) {
        this->fail_connection_(LOG_STR("Encryption request failed"));
      }
      break;
    }
    case ESP_GATTC_REG_FOR_NOTIFY_EVT: {
      if (param->reg_for_notify.handle != this->notify_handle_) {
        break;
      }
      if (param->reg_for_notify.status != ESP_GATT_OK) {
        this->fail_connection_(LOG_STR("Notify registration failed"));
        break;
      }
#ifdef USE_DAIKIN_MADOKA_CONTROLS
      if (!this->notify_handle_ || !this->wwr_handle_ || !this->parent_->connected())
        break;
#endif
      this->node_state = espbt::ClientState::ESTABLISHED;
      this->status_clear_warning();
#ifdef USE_DAIKIN_MADOKA_CONTROLS
      if (this->read_filter_)
        this->schedule_control_read_(CMD_MAINTENANCE, 1500);
      if (this->screen_contrast_number_ || this->screen_brightness_number_ || this->led_ring_number_)
        this->schedule_control_read_(CMD_DISPLAY, 2700);
      if (this->command_status_text_sensor_ && !this->command_status_text_sensor_->has_state())
        this->command_status_text_sensor_->publish_state("Idle");
#endif
      this->update();
      break;
    }
    case ESP_GATTC_NOTIFY_EVT: {
      if (param->notify.handle != this->notify_handle_) {
        ESP_LOGW(TAG, "Different notify handle");
        break;
      }
      this->process_incoming_chunk_(std::span<const uint8_t>{param->notify.value, param->notify.value_len});
      break;
    }
    default:
      break;
  }
}

void DaikinMadoka::update() {
  ESP_LOGV(TAG, "Got update request...");
  if (this->node_state != espbt::ClientState::ESTABLISHED) {
    ESP_LOGV(TAG, "...but device is disconnected");
    return;
  }
  this->poll_pending_ = true;
  if (!this->query_cooldown_)
    this->send_next_query_();
}

void DaikinMadoka::process_incoming_chunk_(std::span<const uint8_t> chunk) {
  switch (this->assembler_.feed(chunk)) {
    case ChunkResult::CHUNK_RESULT_COMPLETE:
      this->parse_cb_(this->assembler_.message());
      break;
    case ChunkResult::CHUNK_RESULT_INVALID_LENGTH:
      ESP_LOGW(TAG, "Chunk discarded: invalid length");
      break;
    case ChunkResult::CHUNK_RESULT_INVALID_ID:
      ESP_LOGW(TAG, "Chunk discarded: invalid chunk id %u", chunk[0]);
      break;
    case ChunkResult::CHUNK_RESULT_TOO_LONG:
      ESP_LOGW(TAG, "Message discarded: too long");
      break;
    case ChunkResult::CHUNK_RESULT_PARTIAL:
      break;
  }
}

void DaikinMadoka::enqueue_query_(uint16_t cmd, std::span<const uint8_t> args) {
#ifdef USE_DAIKIN_MADOKA_CONTROLS
  if (cmd & CMD_SET_FLAG) {
    this->cancel_fan_sync_();
    this->track_command_(cmd, args);
    if (this->sync_fan_speeds_ && cmd == CMD_SET_FAN_SPEED && !this->automatic_write_ && args.size() == 6) {
      this->requested_speed_ = args[2];
      this->cancel_timeout(FAN_RETRY_ID);
      this->attempted_pair_ = UNKNOWN_STATUS;
      this->fan_retry_ready_ = false;
    }
  }
#endif
  Query *same = nullptr;
  Query *mode_behind = nullptr;
  for (Query &queued : this->query_queue_) {
    if (queued.cmd == cmd) {
#ifdef USE_DAIKIN_MADOKA_CONTROLS
      // Each display field has its own confirmation and fits one short frame.
      if (cmd == CMD_SET_DISPLAY && queued.args[0] != args[0])
        continue;
#endif
      same = &queued;
    } else if (cmd == CMD_SET_SETTING_STATUS && queued.cmd == CMD_SET_OPERATION_MODE && same != nullptr) {
      mode_behind = &queued;
    }
  }
  // A command queued again keeps its one entry with the newest values, so the backlog stays bounded
  if (same != nullptr) {
    // Power-on has to follow the mode queued with it, so a mode queued behind an older status
    // entry takes that entry's place
    if (mode_behind != nullptr) {
      std::swap(*same, *mode_behind);
      same = mode_behind;
    }
    if (merge_args(same->args, args))
      return;
  }
  Query query{.cmd = cmd, .args = {}};
  query.args.resize(args.size());
  std::copy(args.begin(), args.end(), query.args.begin());
  if (!this->query_queue_.push(query)) {
    ESP_LOGW(TAG, "Query queue full, dropping command 0x%04X", cmd);
#ifdef USE_DAIKIN_MADOKA_CONTROLS
    if (cmd & CMD_SET_FLAG)
      this->clear_commands_();
#endif
  }
}

void DaikinMadoka::send_next_query_() {
  // BLE being disabled resets the client without a disconnect event, so the queue stops here
  if (this->node_state != espbt::ClientState::ESTABLISHED) {
#ifdef USE_DAIKIN_MADOKA_CONTROLS
    this->clear_controls_();
#endif
    this->query_queue_.clear();
    this->query_cooldown_ = false;
    this->poll_pending_ = false;
    this->get_in_flight_ = false;
    return;
  }
  if (this->query_queue_.empty()) {
    if (!this->poll_pending_) {
      this->query_cooldown_ = false;
      return;
    }
    this->poll_pending_ = false;
    // Chunks left from a partly lost reply must not combine with this batch's replies
    this->assembler_.reset();
    for (auto cmd : POLL_CMDS) {
      this->enqueue_query_(cmd, NO_ARGS);
    }
  }
  const Query &query = this->query_queue_.front();
  const uint16_t cmd = query.cmd;
  const bool is_set = (cmd & CMD_SET_FLAG) != 0;
  // A GET's reply may still be arriving when the next command goes out, so a SET resets only when none is
  if (is_set && !this->get_in_flight_)
    this->assembler_.reset();
#ifdef USE_DAIKIN_MADOKA_CONTROLS
  const bool expired =
      cmd == CMD_RESET_FILTER && (!this->reset_pending_ || (query.args.size() == 3 && !this->cleaning_only_));
  if (cmd == CMD_RESET_FILTER) {
    this->reset_pending_ = false;
    this->cancel_timeout(RESET_ARM_ID);
  }
#else
  constexpr bool expired = false;
#endif
  if (expired) {
    ESP_LOGW(TAG, "Filter request expired or maintenance flags changed");
    this->query_queue_.pop();
  } else if (this->write_query_(query)) {
#ifdef USE_DAIKIN_MADOKA_CONTROLS
    this->sent_command_(query);
    if (cmd == CMD_GET_FAN_SPEED && this->sync_fan_speeds_)
      this->fan_read_pending_ = true;
    if (cmd == CMD_SET_DISPLAY || cmd == CMD_RESET_FILTER)
      this->on_control_sent_(cmd);
#endif
    this->query_queue_.pop();
    this->get_in_flight_ = !is_set;
    if (cmd == CMD_SET_SETTING_STATUS || cmd == CMD_SET_OPERATION_MODE) {
      // The first poll can still report the old mode. Read once more after the last write.
      this->set_timeout(POST_MODE_READ_TIMEOUT_ID, POST_MODE_READ_DELAY_MS, [this]() { this->update(); });
    }
  }
#ifdef USE_DAIKIN_MADOKA_CONTROLS
  else if (cmd == CMD_RESET_FILTER || cmd == CMD_SET_DISPLAY || cmd == CMD_MAINTENANCE || cmd == CMD_DISPLAY ||
           this->automatic_write_) {
    ESP_LOGW(TAG, "Dropping failed one-shot query 0x%04X", cmd);
    this->query_queue_.pop();
    if (cmd != CMD_RESET_FILTER && is_set)
      this->clear_commands_();
  }
#endif
  this->query_cooldown_ = true;
  this->set_timeout(QUERY_TIMEOUT_ID, get_command_cooldown(cmd), [this]() { this->send_next_query_(); });
}

bool DaikinMadoka::write_query_(const Query &query) {
  static_assert(MAX_QUERY_ARGS + MESSAGE_HEADER_SIZE <= MAX_CHUNK_SIZE - 1, "A query must fit in one chunk");
  // Chunk id 0, then the message: length, reserved byte, command, args
  std::array<uint8_t, MAX_CHUNK_SIZE> frame;
  const uint8_t msg_len = MESSAGE_HEADER_SIZE + query.args.size();
  const auto cmd = decode_value<uint16_t>(query.cmd);
  frame[0] = 0;
  frame[1] = msg_len;
  frame[2] = 0;
  frame[3] = cmd[0];
  frame[4] = cmd[1];
  std::copy(query.args.begin(), query.args.end(), frame.begin() + 1 + MESSAGE_HEADER_SIZE);

  ESP_LOGV(TAG, "Writing query. ID: 0x%04X, len: %u", query.cmd, msg_len + 1);
  ESP_LOGV_HEX(TAG, frame.data(), msg_len + 1, MAX_CHUNK_SIZE, "%s");

  return this->parent_->write_char(this->wwr_handle_, frame.data(), msg_len + 1);
}

void DaikinMadoka::update_mode_from_status_() {
  if (!this->power_on_) {
    this->mode = CLIMATE_MODE_OFF;
  } else if (this->device_mode_ < DEVICE_MODES.size()) {
    this->mode = DEVICE_MODES[this->device_mode_];
  }
}

void DaikinMadoka::parse_cb_(std::span<const uint8_t> msg) {
  if (!is_valid_message(msg)) {
    ESP_LOGW(TAG, "Discarding message: invalid length");
    return;
  }

  ESP_LOGV(TAG, "Parsing message. ID: 0x%04X, len: %u", message_function_id(msg), msg.size());
  ESP_LOGV_HEX(TAG, msg.data(), msg.size(), 256, "%s");

#ifdef USE_DAIKIN_MADOKA_CONTROLS
  if (this->controls_online_())
    this->receive_controls_(msg);
#endif
  switch (message_function_id(msg)) {
    case CMD_GET_SETTING_STATUS: {
      if (auto value = find_arg(msg, 0x20); value.size() == 1) {
        this->power_on_ = value[0] == 1;
        this->update_mode_from_status_();
      }
      break;
    }
    case CMD_GET_OPERATION_MODE: {
      if (auto value = find_arg(msg, 0x20); value.size() == 1) {
        this->device_mode_ = value[0];
        this->update_mode_from_status_();
      }
      break;
    }
    case CMD_GET_SETPOINT: {
      if (auto high = find_arg(msg, 0x20); high.size() == 2) {
        this->target_temperature_high = decode_setpoint(high);
      }
      if (auto low = find_arg(msg, 0x21); low.size() == 2) {
        this->target_temperature_low = decode_setpoint(low);
      }
      break;
    }
    case CMD_GET_FAN_SPEED: {
      // Heat mode uses the heating fan speed (0x21); the other modes use the cooling one (0x20)
      auto value = find_arg(msg, this->device_mode_ == DEVICE_MODE_HEAT ? 0x21 : 0x20);
      if (value.size() != 1) {
        break;
      }
      switch (value[0]) {
        case 0:
          this->fan_mode = climate::CLIMATE_FAN_AUTO;
          break;
        case 1:
          this->fan_mode = climate::CLIMATE_FAN_LOW;
          break;
        case 2:
        case 3:
        case 4:
          this->fan_mode = climate::CLIMATE_FAN_MEDIUM;
          break;
        case 5:
          this->fan_mode = climate::CLIMATE_FAN_HIGH;
          break;
        default:
          break;
      }
      break;
    }
    case CMD_GET_SENSOR_INFORMATION: {
      if (auto value = find_arg(msg, 0x40); value.size() == 1) {
        this->current_temperature = static_cast<float>(value[0]);
      }
      this->cancel_timeout(PUBLISH_TIMEOUT_ID);
      this->publish_state();
      return;
    }
    default:
      return;
  }
  this->set_timeout(PUBLISH_TIMEOUT_ID, PUBLISH_DELAY_MS, [this]() { this->publish_state(); });
}

#ifdef USE_DAIKIN_MADOKA_CONTROLS
void DaikinMadoka::set_display_level(uint8_t tag, float value) {
  if (!this->controls_online_() || tag < 0x31 || tag > 0x33 || !std::isfinite(value) || value < 0 || value > 19 ||
      std::floor(value) != value) {
    ESP_LOGW(TAG, "Display setting unavailable or out of range");
    return;
  }
  this->enqueue_query_(CMD_SET_DISPLAY, std::array<uint8_t, 3>{tag, 1, static_cast<uint8_t>(value)});
  if (!this->query_cooldown_) {
    this->send_next_query_();
  }
}

void DaikinMadoka::set_fan_channel(size_t index) {
  static constexpr std::array<uint8_t, 4> SPEEDS{0, 1, 3, 5};
  if (!this->controls_online_() || index >= SPEEDS.size()) {
    ESP_LOGW(TAG, "Fan control unavailable or invalid speed");
    return;
  }
  // Both Home Assistant selectors use the same paired write as the climate control.
  const uint8_t speed = SPEEDS[index];
  this->enqueue_query_(CMD_SET_FAN_SPEED, std::array<uint8_t, 6>{0x20, 1, speed, 0x21, 1, speed});
  this->update();
}

// Validate the whole fan reply before using either channel to change the other.
// Restrict automatic writes to the four speeds exposed by the controls.
struct FanSpeeds {
  std::span<const uint8_t> cool;
  std::span<const uint8_t> heat;
  // Automatic writes and command confirmations require exactly one value per channel.
  bool unique{true};
};

/// A complete first speed can be followed by a truncated record. Check the entire reply
/// before using any field for the climate entity, extended sensors or synchronization.
inline std::optional<FanSpeeds> parse_fan_speeds(std::span<const uint8_t> msg) {
  FanSpeeds result;
  for (size_t pos = MESSAGE_HEADER_SIZE; pos < msg.size();) {
    if (msg.size() - pos < 2) {
      return std::nullopt;
    }
    const uint8_t id = msg[pos++];
    const uint8_t len = msg[pos++];
    const size_t size = len == EMPTY_ARG_LENGTH ? 0 : len;
    if (size > msg.size() - pos) {
      return std::nullopt;
    }
    if (id == 0x20 || id == 0x21) {
      auto &speed = id == 0x20 ? result.cool : result.heat;
      if (size == 0 || !speed.empty()) {
        result.unique = false;
      }
      if (size != 0) {
        if (size != 1 || msg[pos] > 5 || (!speed.empty() && speed[0] != msg[pos])) {
          return std::nullopt;
        }
        speed = msg.subspan(pos, size);
      }
    }
    pos += size;
  }
  return result;
}

static bool read_fan_pair(std::span<const uint8_t> msg, uint8_t &cool, uint8_t &heat) {
  const auto speeds = parse_fan_speeds(msg);
  if (!speeds || !speeds->unique || speeds->cool.empty() || speeds->heat.empty()) {
    return false;
  }
  cool = speeds->cool[0];
  heat = speeds->heat[0];
  const auto supported = [](uint8_t speed) { return speed == 0 || speed == 1 || speed == 3 || speed == 5; };
  return supported(cool) && supported(heat);
}

void DaikinMadoka::cancel_fan_sync_() {
  this->cancel_timeout(FAN_SYNC_ID);
  this->fan_read_pending_ = false;
  this->candidate_pair_ = this->candidate_speed_ = UNKNOWN_STATUS;
}

void DaikinMadoka::observe_fan_speeds_(std::span<const uint8_t> msg) {
  uint8_t cool, heat;
  if (!read_fan_pair(msg, cool, heat) || this->pending_commands_[3].cmd) {
    this->cancel_fan_sync_();
    return;
  }
  if (!this->fan_read_pending_) {
    // An unsolicited or duplicate notification cannot confirm a proposal.
    if (this->candidate_pair_ != ((cool << 4) | heat)) {
      this->cancel_fan_sync_();
    }
    return;
  }
  this->fan_read_pending_ = false;
  if (cool == heat) {
    this->cancel_fan_sync_();
    this->shared_speed_ = cool;
    this->requested_speed_ = UNKNOWN_STATUS;
    this->attempted_pair_ = UNKNOWN_STATUS;
    this->cancel_timeout(FAN_RETRY_ID);
    this->fan_retry_ready_ = false;
    return;
  }

  if (this->command_type_) {
    this->cancel_fan_sync_();
    return;
  }
  // Follow an edit to either channel, even the inactive one. With no unambiguous
  // edit (including at boot), use the same channel as the climate entity.
  uint8_t target;
  if (this->requested_speed_ != cool && this->requested_speed_ != heat) {
    this->requested_speed_ = UNKNOWN_STATUS;
  }
  if (this->requested_speed_ != UNKNOWN_STATUS) {
    target = this->requested_speed_;
  } else if (this->shared_speed_ == cool || this->shared_speed_ == heat) {
    target = this->shared_speed_ == cool ? heat : cool;
  } else if (this->mode_known_) {
    target = this->device_mode_ == DEVICE_MODE_HEAT ? heat : cool;
  } else {
    this->cancel_fan_sync_();
    return;
  }
  const uint8_t pair = (cool << 4) | heat;
  if (this->attempted_pair_ == pair && !this->fan_retry_ready_) {
    this->cancel_fan_sync_();
    return;
  }
  if (this->candidate_pair_ != pair || this->candidate_speed_ != target) {
    this->cancel_timeout(FAN_SYNC_ID);
    this->candidate_pair_ = pair;
    this->candidate_speed_ = target;
    return;
  }

  // Two distinct reads agreed. Let the poll finish and yield to any user action.
  this->set_timeout(FAN_SYNC_ID, 500, [this, pair, target]() {
    if (!this->controls_online_() || this->candidate_pair_ != pair || this->candidate_speed_ != target ||
        this->command_type_ || this->query_cooldown_ || this->poll_pending_ || !this->query_queue_.empty()) {
      return;
    }
    // At most one delayed retry per persistent mismatch, only after two more
    // fresh reads. Never leave a failed background command ahead of OFF.
    this->cancel_timeout(FAN_RETRY_ID);
    this->fan_retry_ready_ = false;
    if (this->attempted_pair_ != pair) {
      this->set_timeout(FAN_RETRY_ID, 60000, [this]() { this->fan_retry_ready_ = true; });
    }
    this->attempted_pair_ = pair;
    ESP_LOGI(TAG, "[%s] Synchronizing fan speeds to %u", this->parent_->address_str(), target);
    this->automatic_write_ = true;
    this->enqueue_query_(CMD_SET_FAN_SPEED, std::array<uint8_t, 6>{0x20, 1, target, 0x21, 1, target});
    this->update();
    this->automatic_write_ = false;
  });
}

// Only an explicit button press reaches this path. A reset is never retried or restored on boot.
void DaikinMadoka::send_filter_action_(bool include_timer) {
  if (!this->controls_online_() || this->reset_pending_ || this->reset_lock_) {
    ESP_LOGW(TAG, "Filter request blocked while offline or busy");
    return;
  }
  if (!include_timer && !this->cleaning_only_) {
    ESP_LOGW(TAG, "Dismissal requires a current cleaning-only reminder");
    return;
  }
  // An expired action may still be queued. Never merge sign and timer requests.
  for (const Query &queued : this->query_queue_) {
    if (queued.cmd == CMD_RESET_FILTER) {
      ESP_LOGW(TAG, "Filter action already queued");
      return;
    }
  }
  this->reset_pending_ = true;
  this->set_timeout(RESET_ARM_ID, 2500, [this]() { this->reset_pending_ = false; });
  if (include_timer) {
    this->enqueue_query_(CMD_RESET_FILTER, std::array<uint8_t, 6>{0x51, 1, 1, 0xFE, 1, 1});
  } else {
    this->enqueue_query_(CMD_RESET_FILTER, std::array<uint8_t, 3>{0x51, 1, 1});
  }
  if (!this->query_cooldown_) {
    this->send_next_query_();
  }
}

void DaikinMadoka::on_control_sent_(uint16_t cmd) {
  if (cmd == CMD_SET_DISPLAY) {
    this->schedule_control_read_(CMD_DISPLAY, 600, true);
  } else if (cmd == CMD_RESET_FILTER) {
    this->reset_lock_ = true;
    this->reset_submissions_++;
    this->filter_reply_pending_ = true;
    this->set_timeout(RESET_LOCK_ID, 30000, [this]() { this->reset_lock_ = false; });
    this->cleaning_only_ = false;
    this->schedule_control_read_(CMD_MAINTENANCE, 1200, true);
  }
}

void DaikinMadoka::publish_command_(const char *state) {
  char status[48];
  std::snprintf(status, sizeof(status), "%s (%s)", state, this->command_type_);
  if (this->command_status_text_sensor_)
    this->command_status_text_sensor_->publish_state(status);
}

void DaikinMadoka::track_command_(uint16_t cmd, std::span<const uint8_t> args) {
  if (!this->command_status_text_sensor_ && !this->sync_fan_speeds_) {
    return;
  }
  // The filter reset is deliberately excluded. A receipt cannot prove a timer was cleared.
  const char *type;
  size_t slot;
  switch (cmd) {
    case CMD_SET_SETTING_STATUS:
    case CMD_SET_OPERATION_MODE:
      type = "Power/mode";
      slot = cmd == CMD_SET_SETTING_STATUS ? 0 : 1;
      break;
    case CMD_SET_SETPOINT:
      type = "Temperature";
      slot = 2;
      break;
    case CMD_SET_FAN_SPEED:
      type = "Fan";
      slot = 3;
      break;
    case CMD_SET_DISPLAY:
      if (args.empty() || args[0] < 0x31 || args[0] > 0x33) {
        return;
      }
      type = "Display";
      slot = 4 + args[0] - 0x31;
      break;
    default:
      return;
  }
  auto &pending = this->pending_commands_[slot];
  this->command_type_ = this->command_type_ && strcmp(this->command_type_, type) != 0 ? "Multiple" : type;
  // A second one-sided temperature change keeps the first field until both have been checked.
  if (!merge_args(pending.args, args)) {
    ESP_LOGW(TAG, "Cannot track the requested fields");
    this->clear_commands_();
    return;
  }
  pending.cmd = cmd;
  pending.sent = false;
  pending.read_started = false;
  this->verification_round_ = 0;
  this->set_timeout(COMMAND_READ_ID, 3000, [this]() { this->verify_commands_(); });
  this->publish_command_("Pending");
}

void DaikinMadoka::sent_command_(const Query &query) {
  if (!this->command_type_) {
    return;
  }
  for (auto &pending : this->pending_commands_) {
    if (!pending.cmd) {
      continue;
    }
    if (pending.cmd == query.cmd && (query.cmd != CMD_SET_DISPLAY || pending.args[0] == query.args[0])) {
      pending.sent = true;
    } else if (pending.sent && query.cmd == (pending.cmd & ~CMD_SET_FLAG)) {
      // Do not accept notifications already arriving when the setting was queued or sent.
      pending.read_started = true;
    }
  }
}

void DaikinMadoka::check_command_(std::span<const uint8_t> msg) {
  if (!this->command_type_) {
    return;
  }
  const auto cmd = message_function_id(msg);
  if (cmd == CMD_GET_FAN_SPEED && this->pending_commands_[3].cmd == CMD_SET_FAN_SPEED) {
    uint8_t cool, heat;
    if (!read_fan_pair(msg, cool, heat)) {
      return;
    }
  }
  for (auto &pending : this->pending_commands_) {
    if (!pending.read_started || cmd != (pending.cmd & ~CMD_SET_FLAG)) {
      continue;
    }
    // Both halves of a paired write must match in one reply, regardless of record order.
    bool matches = true;
    for (size_t i = 0; i < pending.args.size();) {
      const auto actual = find_arg(msg, pending.args[i]);
      const auto size = pending.args[i + 1];
      if (actual.size() != size || !std::equal(actual.begin(), actual.end(), pending.args.begin() + i + 2)) {
        matches = false;
        break;
      }
      i += size + 2;
    }
    if (matches) {
      pending = {};
    }
  }
  for (const auto &pending : this->pending_commands_) {
    if (pending.cmd) {
      return;
    }
  }
  this->cancel_timeout(COMMAND_READ_ID);
  this->publish_command_("Confirmed");
  this->command_type_ = nullptr;
}

void DaikinMadoka::verify_commands_() {
  if (!this->command_type_) {
    return;
  }
  if (!this->controls_online_() || this->verification_round_ >= 2) {
    this->clear_commands_();
    return;
  }
  // The ordinary post-write read is first. Only retry outstanding reads, never the setting.
  ++this->verification_round_;
  this->set_timeout(COMMAND_READ_ID, 3000, [this]() { this->verify_commands_(); });
  if (this->query_cooldown_ || !this->query_queue_.empty())
    return;
  for (const auto &pending : this->pending_commands_) {
    if (pending.sent) {
      this->enqueue_query_(pending.cmd & ~CMD_SET_FLAG, NO_ARGS);
    }
  }
  if (!this->query_cooldown_ && !this->query_queue_.empty()) {
    this->send_next_query_();
  }
}

void DaikinMadoka::clear_commands_() {
  if (!this->command_type_) {
    return;
  }
  this->cancel_timeout(COMMAND_READ_ID);
  this->pending_commands_ = {};
  this->publish_command_("Unconfirmed");
  this->command_type_ = nullptr;
}

void DaikinMadoka::schedule_control_read_(uint16_t cmd, uint32_t delay_ms, bool verify) {
  // A stale notification can reschedule a periodic poll. Keep the post-write read independent.
  const auto id = cmd == CMD_DISPLAY ? (verify ? DISPLAY_VERIFY_ID : DISPLAY_READ_ID)
                                     : (verify ? FILTER_VERIFY_ID : FILTER_READ_ID);
  this->set_timeout(id, delay_ms, [this, cmd, verify]() {
    if (!this->controls_online_())
      return;
    if (this->query_cooldown_ || this->poll_pending_ || !this->query_queue_.empty()) {
      this->schedule_control_read_(cmd, 500, verify);
      return;
    }
    if (cmd == CMD_DISPLAY || this->read_filter_)
      this->schedule_control_read_(cmd, 15000);
    this->enqueue_query_(cmd, NO_ARGS);
    this->send_next_query_();
  });
}

static void publish_level(number::Number *control, std::span<const uint8_t> field) {
  if (!control)
    return;
  if (field.size() == 1 && field[0] <= 19) {
    if (!control->has_state() || control->state != field[0])
      control->publish_state(field[0]);
  } else if (control->has_state()) {
    control->publish_state(NAN);
    control->set_has_state(false);
  }
}

static void publish_speed(select::Select *control, std::span<const uint8_t> field) {
  if (!control)
    return;
  static constexpr std::array<uint8_t, 6> INDEX{0, 1, 2, 2, 2, 3};
  if (field.size() == 1 && field[0] < INDEX.size()) {
    const auto index = INDEX[field[0]];
    if (!control->has_state() || control->active_index() != index)
      control->publish_state(static_cast<size_t>(index));
  } else if (control->has_state()) {
    if (const auto last = control->active_index())
      control->publish_state(*last);
    control->set_has_state(false);
  }
}

void DaikinMadoka::receive_controls_(std::span<const uint8_t> msg) {
  const auto cmd = message_function_id(msg);
  // A receipt only tracks delivery. The maintenance timer has no confirmed readback.
  if (cmd == CMD_RESET_FILTER && this->reset_lock_ && this->filter_reply_pending_) {
    this->filter_reply_pending_ = false;
    this->reset_replies_++;
    return;
  }
  // A truncated or duplicate field cannot authorize a filter action or confirm a write.
  std::array<uint8_t, 32> seen{};
  for (size_t pos = MESSAGE_HEADER_SIZE; pos < msg.size();) {
    if (msg.size() - pos < 2) {
      if (cmd == CMD_MAINTENANCE)
        this->cleaning_only_ = false;
      if (cmd == CMD_GET_FAN_SPEED)
        this->cancel_fan_sync_();
      return;
    }
    const auto tag = msg[pos++];
    const auto len = msg[pos++];
    const auto bit = 1U << (tag % 8);
    if ((seen[tag / 8] & bit) || (len != EMPTY_ARG_LENGTH && len > msg.size() - pos)) {
      if (cmd == CMD_MAINTENANCE)
        this->cleaning_only_ = false;
      if (cmd == CMD_GET_FAN_SPEED)
        this->cancel_fan_sync_();
      return;
    }
    seen[tag / 8] |= bit;
    if (len != EMPTY_ARG_LENGTH)
      pos += len;
  }
  switch (cmd) {
    case CMD_GET_OPERATION_MODE: {
      const auto mode = find_arg(msg, 0x20);
      this->mode_known_ = mode.size() == 1 && mode[0] < DEVICE_MODES.size();
      if (!this->mode_known_ || mode[0] != this->device_mode_)
        this->cancel_fan_sync_();
      break;
    }
    case CMD_MAINTENANCE: {
      const auto flags = find_arg(msg, 0x62);
      this->cleaning_only_ = this->read_filter_ && flags.size() == 1 && flags[0] == 1;
      if (this->read_filter_) {
        this->schedule_control_read_(cmd, 30000);
        this->set_timeout(FILTER_EXPIRE_ID, 90000, [this]() { this->cleaning_only_ = false; });
      }
      break;
    }
    case CMD_DISPLAY:
      if (!this->screen_contrast_number_ && !this->screen_brightness_number_ && !this->led_ring_number_)
        return;
      publish_level(this->screen_contrast_number_, find_arg(msg, 0x31));
      publish_level(this->screen_brightness_number_, find_arg(msg, 0x32));
      publish_level(this->led_ring_number_, find_arg(msg, 0x33));
      this->schedule_control_read_(cmd, 120000);
      this->set_timeout(DISPLAY_EXPIRE_ID, 360000, [this]() {
        publish_level(this->screen_contrast_number_, {});
        publish_level(this->screen_brightness_number_, {});
        publish_level(this->led_ring_number_, {});
      });
      break;
    case CMD_GET_FAN_SPEED:
      if (this->sync_fan_speeds_)
        this->observe_fan_speeds_(msg);
      if (const auto speeds = parse_fan_speeds(msg); speeds && speeds->unique) {
        publish_speed(this->cooling_speed_select_, speeds->cool);
        publish_speed(this->heating_speed_select_, speeds->heat);
        if (this->sync_fan_speeds_ || this->heating_speed_select_ || this->cooling_speed_select_) {
          this->set_timeout(FAN_EXPIRE_ID, 45000, [this]() {
            this->cancel_fan_sync_();
            this->shared_speed_ = this->requested_speed_ = UNKNOWN_STATUS;
            publish_speed(this->heating_speed_select_, {});
            publish_speed(this->cooling_speed_select_, {});
          });
        }
      }
      break;
    default:
      break;
  }
  this->check_command_(msg);
}

void DaikinMadoka::clear_controls_() {
  this->filter_reply_pending_ = false;
  this->clear_commands_();
  this->cancel_fan_sync_();
  for (const auto id : {FILTER_READ_ID, DISPLAY_READ_ID, DISPLAY_VERIFY_ID, FILTER_VERIFY_ID, FILTER_EXPIRE_ID,
                        DISPLAY_EXPIRE_ID, FAN_EXPIRE_ID, FAN_RETRY_ID, RESET_ARM_ID})
    this->cancel_timeout(id);
  this->mode_known_ = this->reset_pending_ = this->cleaning_only_ = this->fan_retry_ready_ = false;
  this->shared_speed_ = this->requested_speed_ = this->attempted_pair_ = UNKNOWN_STATUS;
  publish_speed(this->heating_speed_select_, {});
  publish_speed(this->cooling_speed_select_, {});
  publish_level(this->screen_contrast_number_, {});
  publish_level(this->screen_brightness_number_, {});
  publish_level(this->led_ring_number_, {});
}
#endif

}  // namespace esphome::daikin_madoka

#endif
