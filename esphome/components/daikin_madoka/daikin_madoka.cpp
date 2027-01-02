#include "daikin_madoka.h"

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
#ifdef USE_DAIKIN_MADOKA_READINGS
    case ESP_GATTC_CLOSE_EVT:
      if (this->readings_active_) {
        this->stop_readings_();
        this->publish_state();
      }
      break;
#endif
    case ESP_GATTC_DISCONNECT_EVT: {
#ifdef USE_DAIKIN_MADOKA_READINGS
      this->stop_readings_();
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
      this->node_state = espbt::ClientState::ESTABLISHED;
      this->status_clear_warning();
#ifdef USE_DAIKIN_MADOKA_READINGS
      this->start_readings_();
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
  Query *same = nullptr;
  Query *mode_behind = nullptr;
  for (Query &queued : this->query_queue_) {
    if (queued.cmd == cmd) {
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
  }
}

void DaikinMadoka::send_next_query_(bool background) {
  // BLE being disabled resets the client without a disconnect event, so the queue stops here
  if (this->node_state != espbt::ClientState::ESTABLISHED) {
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
  // The timer owns background retries. A failed fallback must not block a user command.
  if (this->write_query_(query)) {
    this->query_queue_.pop();
    this->get_in_flight_ = !is_set;
    if (cmd == CMD_SET_SETTING_STATUS || cmd == CMD_SET_OPERATION_MODE) {
      // The first poll can still report the old mode. Read once more after the last write.
      this->set_timeout(POST_MODE_READ_TIMEOUT_ID, POST_MODE_READ_DELAY_MS, [this]() { this->update(); });
    }
  } else if (background) {
    this->query_queue_.pop();
  }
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
#ifdef USE_DAIKIN_MADOKA_READINGS
  // Keep the last confirmed climate mode for display until the power reply is fresh.
  if (this->readings_enabled_ && !this->power_known_)
    return;
#endif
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

#ifdef USE_DAIKIN_MADOKA_READINGS
  if (this->readings_enabled_ && !this->receive_readings_(msg))
    return;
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
#ifdef USE_DAIKIN_MADOKA_READINGS
      if (this->readings_enabled_) {
        this->target_temperature_high = decode_target(find_arg(msg, 0x20));
        this->target_temperature_low = decode_target(find_arg(msg, 0x21));
        break;
      }
#endif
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
#ifdef USE_DAIKIN_MADOKA_READINGS
      // Before the mode is known, only a shared fan speed is unambiguous.
      if (this->readings_enabled_ && this->device_mode_ == UNKNOWN_STATUS) {
        const auto heat = find_arg(msg, 0x21);
        if (heat.size() != 1 || heat[0] != value[0])
          break;
      }
#endif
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
      const auto value = find_arg(msg, 0x40);
      // Preserve the climate-only interpretation when optional sensors are not configured.
      if (value.size() == 1)
        this->current_temperature = static_cast<float>(value[0]);
#ifdef USE_DAIKIN_MADOKA_READINGS
      if (this->readings_enabled_)
        this->current_temperature = decode_room_temperature(value);
#endif
      this->cancel_timeout(PUBLISH_TIMEOUT_ID);
      this->publish_state();
      return;
    }
    default:
      return;
  }
  this->set_timeout(PUBLISH_TIMEOUT_ID, PUBLISH_DELAY_MS, [this]() { this->publish_state(); });
}

#ifdef USE_DAIKIN_MADOKA_READINGS
// A zero refresh interval means the normal climate poll supplies these readings.
namespace {
struct ReadingGroup {
  uint16_t cmd;
  uint32_t refresh_ms;
  uint32_t expiry_ms;
};
constexpr ReadingGroup READING_GROUPS[] = {
    {0x0100, 30000, 90000},       // maintenance flags, faults and operating status
    {0x0302, 120000, 360000},     // display settings
    {0x0130, 3600000, 10800000},  // controller and BLE versions
    {0x0000, 3600000, 10800000},  // API version and capabilities
    {CMD_GET_SETTING_STATUS, 0, 45000},
    {CMD_GET_OPERATION_MODE, 0, 45000},
    {CMD_GET_SETPOINT, 0, 45000},
    {CMD_GET_FAN_SPEED, 0, 45000},
    {CMD_GET_SENSOR_INFORMATION, 0, 45000},
};
constexpr uint32_t READ_TIMER = 0x10000;
constexpr uint32_t EXPIRY_TIMER = 0x20000;
}  // namespace

bool DaikinMadoka::check_readings_link_() {
  if (this->readings_active_ && (this->node_state != espbt::ClientState::ESTABLISHED || !this->parent_->connected())) {
    this->stop_readings_();
    this->publish_state();
  }
  return this->readings_active_;
}

void DaikinMadoka::start_readings_() {
  if (!this->readings_enabled_) {
    return;
  }
  this->readings_active_ = true;
  this->device_mode_ = UNKNOWN_STATUS;
  this->power_known_ = false;
  if (this->controller_connected_binary_sensor_)
    this->controller_connected_binary_sensor_->publish_state(true);
  uint32_t delay_ms = 1500;
  for (const auto &group : READING_GROUPS) {
    if (group.refresh_ms == 0 || !this->has_background_reading(group.cmd)) {
      continue;
    }
    this->schedule_read_(group.cmd, delay_ms);
    delay_ms += 1200;
  }
}

void DaikinMadoka::stop_readings_() {
  if (!this->readings_active_)
    return;
  this->readings_active_ = false;
  if (this->controller_connected_binary_sensor_)
    this->controller_connected_binary_sensor_->publish_state(false);
  for (const auto &group : READING_GROUPS) {
    this->cancel_timeout(READ_TIMER + group.cmd);
    this->cancel_timeout(EXPIRY_TIMER + group.cmd);
  }
  this->clear_readings();
  this->current_temperature = NAN;
  this->target_temperature_low = NAN;
  this->target_temperature_high = NAN;
}

void DaikinMadoka::schedule_read_(uint16_t cmd, uint32_t delay_ms) {
  this->set_timeout(READ_TIMER + cmd, delay_ms, [this, cmd]() {
    if (!this->check_readings_link_())
      return;
    // Leave climate traffic in front of background reads.
    if (this->query_cooldown_ || this->poll_pending_ || !this->query_queue_.empty()) {
      this->schedule_read_(cmd, 1000);
      return;
    }
    // A reply replaces this retry with the normal, slower refresh.
    this->schedule_read_(cmd, 15000);
    this->enqueue_query_(cmd, NO_ARGS);
    this->send_next_query_(true);
  });
}

bool DaikinMadoka::receive_readings_(std::span<const uint8_t> msg) {
  if (!this->check_readings_link_()) {
    return false;
  }
  const auto cmd = message_function_id(msg);
  // A model query can return an empty maintenance frame. A ring-only reply is not a full refresh.
  if (cmd == 0x0130 && find_arg(msg, 0x45).empty() && find_arg(msg, 0x46).empty()) {
    return false;
  }
  if (cmd == 0x0302 && find_arg(msg, 0x31).empty() && find_arg(msg, 0x32).empty()) {
    return false;
  }
  for (const auto &group : READING_GROUPS) {
    if (group.cmd != cmd || (group.refresh_ms != 0 && !this->has_background_reading(cmd))) {
      continue;
    }
    if (!this->parse_readings(msg))
      return false;
    // A normal climate poll replaces this fallback before it fires.
    const bool climate_group = group.refresh_ms == 0;
    this->schedule_read_(cmd, climate_group ? 24000 : group.refresh_ms);
    this->set_timeout(EXPIRY_TIMER + cmd, group.expiry_ms, [this, cmd, climate_group]() {
      this->clear_group(cmd);
      if (climate_group) {
        this->cancel_timeout(READ_TIMER + cmd);
        this->expire_climate_(cmd);
      }
    });
    // Power and mode arrive separately. An empty field cannot confirm the other one.
    if (cmd == CMD_GET_SETTING_STATUS || cmd == CMD_GET_OPERATION_MODE) {
      const auto value = find_arg(msg, 0x20);
      if (cmd == CMD_GET_SETTING_STATUS) {
        this->power_known_ = value.size() == 1 && value[0] <= 1;
        return this->power_known_;
      }
      if (value.size() != 1 || value[0] >= DEVICE_MODES.size()) {
        this->device_mode_ = UNKNOWN_STATUS;
        return false;
      }
    }
    return true;
  }
  return false;
}

void DaikinMadoka::expire_climate_(uint16_t cmd) {
  switch (cmd) {
    case CMD_GET_SETTING_STATUS:
      this->power_known_ = false;
      return;
    case CMD_GET_OPERATION_MODE:
      this->device_mode_ = UNKNOWN_STATUS;
      return;
    case CMD_GET_SETPOINT:
      this->target_temperature_low = NAN;
      this->target_temperature_high = NAN;
      break;
    case CMD_GET_SENSOR_INFORMATION:
      this->current_temperature = NAN;
      break;
    default:
      return;
  }
  this->publish_state();
}

#endif

}  // namespace esphome::daikin_madoka

#endif
