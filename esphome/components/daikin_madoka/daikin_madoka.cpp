#include "daikin_madoka.h"

#include <algorithm>
#include <cinttypes>
#include "esphome/core/helpers.h"
#include "esphome/core/version.h"
#include "esphome/core/macros.h"
#include "esphome/core/log.h"

#ifdef USE_ESP32

namespace esphome::daikin_madoka {

using namespace esphome::climate;

ESPHOME_LOG_TAG(TAG, "daikin_madoka");

// Indexed by the device's operation mode byte
static constexpr std::array<ClimateMode, 5> DEVICE_MODES{CLIMATE_MODE_FAN_ONLY, CLIMATE_MODE_DRY,
                                                         CLIMATE_MODE_HEAT_COOL, CLIMATE_MODE_COOL, CLIMATE_MODE_HEAT};
static constexpr uint8_t DEVICE_MODE_HEAT = 4;
// Publishes the parsed state when the poll's last reply, SENSOR_INFORMATION, does not arrive
static constexpr uint32_t PUBLISH_DELAY_MS = 800;

void DaikinMadoka::dump_config() { LOG_CLIMATE(TAG, "Daikin Madoka Climate Controller", this); }

static constexpr uint32_t POST_MODE_READ_DELAY_MS = 2000;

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

  const auto mode_opt = call.get_mode();
  // A missing profile or invalid target must never prevent an explicit OFF.
  if (mode_opt == CLIMATE_MODE_OFF) {
    this->enqueue_query_(CMD_SET_SETTING_STATUS, std::array<uint8_t, 3>{0x20, 0x01, 0});
  }
  auto low = call.get_target_temperature_low();
  auto high = call.get_target_temperature_high();
  QueryArgs setpoint_args;
#ifdef USE_DAIKIN_MADOKA_ADAPTIVE_SETPOINTS
  if (this->adaptive_setpoints_) {
    const auto scalar = call.get_target_temperature();
    if (scalar || low || high) {
      if (scalar) {
        this->reject_temperature_();
        return;
      }
      setpoint_args = this->encode_setpoints_(low, high, mode_opt);
      if (!this->link_active_ || setpoint_args.empty()) {
        this->reject_temperature_();
        return;
      }
    }
  } else
#endif
  {
    if (high) {
      append_setpoint(setpoint_args, 0x20, *high);
    }
    if (low) {
      append_setpoint(setpoint_args, 0x21, *low);
    }
  }

  const bool requires_profile = this->adaptive_setpoints_ && !setpoint_args.empty();
  bool power_on = false;
  if (mode_opt.has_value() && mode_opt != CLIMATE_MODE_OFF) {
    const ClimateMode mode = mode_opt.value();
    const auto *it = std::find(DEVICE_MODES.begin(), DEVICE_MODES.end(), mode);
    if (it == DEVICE_MODES.end()) {
      ESP_LOGW(TAG, "Unsupported mode: %d", mode);
    } else {
      const auto device_mode = static_cast<uint8_t>(it - DEVICE_MODES.begin());
      power_on = this->enqueue_query_(CMD_SET_OPERATION_MODE, std::array<uint8_t, 3>{0x20, 0x01, device_mode},
                                      requires_profile);
    }
  }
  if (!setpoint_args.empty() && !this->enqueue_query_(CMD_SET_SETPOINT, setpoint_args, requires_profile)) {
    power_on = false;
  }
  if (power_on) {
    this->enqueue_query_(CMD_SET_SETTING_STATUS, std::array<uint8_t, 3>{0x20, 0x01, 1}, requires_profile);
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
                           std::array<uint8_t, 6>{0x20, 0x01, fan_mode_out, 0x21, 0x01, fan_mode_out},
                           requires_profile);
    }
  }
  this->update();
}

#ifdef USE_DAIKIN_MADOKA_ADAPTIVE_SETPOINTS
QueryArgs DaikinMadoka::encode_setpoints_(std::optional<float> low, std::optional<float> high,
                                          std::optional<ClimateMode> requested_mode) {
  float heat = this->heat_;
  float cool = this->cool_;
  // Two independent edits may merge before the next poll. Validate the pair that will be sent.
  if (this->setpoints_.profile == TargetProfile::TARGET_PROFILE_INDEPENDENT) {
    for (const auto &query : this->query_queue_) {
      if (query.cmd == CMD_SET_OPERATION_MODE && !requested_mode && query.args.size() == 3) {
        requested_mode = DEVICE_MODES[query.args[2]];
      } else if (query.cmd == CMD_SET_SETPOINT) {
        const std::span<const uint8_t> args(query.args.begin(), query.args.size());
        for (size_t i = 0; i + 4 <= args.size(); i += 4) {
          (args[i] == 0x21 ? heat : cool) = decode_setpoint(args.subspan(i + 2, 2));
        }
      }
    }
  }
  return this->setpoints_.encode(low, high, heat, cool, requested_mode.value_or(this->mode) == CLIMATE_MODE_HEAT_COOL);
}

void DaikinMadoka::set_profile_(const SetpointConfig &profile) {
  const bool changed = !(this->setpoints_ == profile);
  this->setpoints_ = profile;
  if (!changed) {
    return;
  }
  // Do not start the unit with an outdated target after the rules change.
  for (auto &query : this->query_queue_) {
    if (query.requires_profile) {
      query.args = {};
    }
  }
}

void DaikinMadoka::clear_setpoints_() {
  this->set_profile_({});
  this->heat_ = this->cool_ = NAN;
  this->refresh_climate_targets_();
  this->publish_state();
}

void DaikinMadoka::refresh_climate_targets_() {
  this->target_temperature_low = this->heat_;
  this->target_temperature_high = this->cool_;
}

void DaikinMadoka::reject_temperature_() {
  ESP_LOGW(TAG, "Waiting for a recognized setpoint profile or a target within its limits");
  this->publish_state();
  this->update();
}
#endif

void DaikinMadoka::fail_connection_(const LogString *reason) {
  ESP_LOGW(TAG, "[%s] %s, disconnecting", this->parent_->address_str(), LOG_STR_ARG(reason));
  this->status_set_warning(reason);
  this->parent_->disconnect();
}

void DaikinMadoka::gap_event_handler(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t *param) {
  switch (event) {
    case ESP_GAP_BLE_NC_REQ_EVT:
      if (!this->parent()->check_addr(param->ble_security.key_notif.bd_addr)) {
        return;
      }
      esp_ble_confirm_reply(param->ble_security.key_notif.bd_addr, true);
      ESP_LOGI(TAG, "ESP_GAP_BLE_NC_REQ_EVT, the passkey Notify number: %06" PRIu32,
               param->ble_security.key_notif.passkey);
      break;
    case ESP_GAP_BLE_AUTH_CMPL_EVT: {
      if (!this->parent()->check_addr(param->ble_security.auth_cmpl.bd_addr)) {
        return;
      }
      if (!param->ble_security.auth_cmpl.success) {
        ESP_LOGW(TAG, "Authentication failed, reason: 0x%x", param->ble_security.auth_cmpl.fail_reason);
        this->fail_connection_(LOG_STR("Pairing failed"));
        break;
      }
      // Discard the previous session before a poll or old timeout can clear the new handles.
      this->check_link_();
#if ESPHOME_VERSION_CODE < VERSION_CODE(2027, 1, 0)
      auto *nfy = this->parent_->get_characteristic(MADOKA_SERVICE_UUID, NOTIFY_CHARACTERISTIC_UUID);
      auto *wwr = this->parent_->get_characteristic(MADOKA_SERVICE_UUID, WWR_CHARACTERISTIC_UUID);
      if (nfy == nullptr || wwr == nullptr) {
        this->fail_connection_(LOG_STR("Madoka control service not found"));
        break;
      }
      this->notify_handle_ = nfy->handle;
      this->wwr_handle_ = wwr->handle;

#else
      this->notify_handle_ = this->parent_->find_char_handle(MADOKA_SERVICE_UUID, NOTIFY_CHARACTERISTIC_UUID);
      this->wwr_handle_ = this->parent_->find_char_handle(MADOKA_SERVICE_UUID, WWR_CHARACTERISTIC_UUID);
      if (this->notify_handle_ == 0 || this->wwr_handle_ == 0) {
        this->fail_connection_(LOG_STR("Madoka control service not found"));
        break;
      }

#endif
      if (this->parent_->register_for_notify(this->notify_handle_) != ESP_OK) {
        this->fail_connection_(LOG_STR("Notify registration failed"));
      }
      break;
    }
    default:
      break;
  }
}

void DaikinMadoka::clear_link_state_() {
  this->link_active_ = false;
#ifdef USE_DAIKIN_MADOKA_ADAPTIVE_SETPOINTS
  this->cancel_timeout(SETPOINT_TIMEOUT_ID);
  this->set_profile_({});
  this->heat_ = this->cool_ = NAN;
#endif

  this->current_temperature = NAN;
  this->target_temperature_low = NAN;
  this->target_temperature_high = NAN;
  // ClimateMode has no unknown value. Keep the last confirmed mode, never synthesize OFF.
  this->power_known_ = false;
  this->power_on_ = false;
  this->device_mode_ = 0xFF;
  this->fan_mode.reset();
  this->publish_state();

  this->assembler_.reset();
  this->cancel_timeout(QUERY_TIMEOUT_ID);
  this->cancel_timeout(PUBLISH_TIMEOUT_ID);
  this->cancel_timeout(POST_MODE_READ_TIMEOUT_ID);
  this->query_cooldown_ = false;
  this->query_queue_.clear();
  this->poll_pending_ = false;
  this->get_in_flight_ = false;
}

void DaikinMadoka::check_link_() {
  // Disabling the Bluetooth stack can bypass ESP_GATTC_DISCONNECT_EVT.
  if (this->link_active_) {
    this->notify_handle_ = 0;
    this->wwr_handle_ = 0;
    this->clear_link_state_();
  }
}

void DaikinMadoka::gattc_event_handler(esp_gattc_cb_event_t event, esp_gatt_if_t gattc_if,
                                       esp_ble_gattc_cb_param_t *param) {
  switch (event) {
    case ESP_GATTC_DISCONNECT_EVT: {
      this->check_link_();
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
      this->link_active_ = true;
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
    this->check_link_();
    return;
  }
  this->poll_pending_ = true;
  if (!this->query_cooldown_) {
    this->send_next_query_();
  }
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

bool DaikinMadoka::enqueue_query_(uint16_t cmd, std::span<const uint8_t> args, bool requires_profile) {
  Query *same = nullptr;
  const bool power_on = cmd == CMD_SET_SETTING_STATUS && args[2] == 1;
  for (Query &queued : this->query_queue_) {
    if (queued.cmd == cmd) {
      same = &queued;
    } else if (same != nullptr && (power_on || cmd == CMD_SET_SETPOINT) &&
               (queued.cmd == CMD_SET_OPERATION_MODE || queued.cmd == CMD_SET_SETPOINT)) {
      // Preserve mode -> target -> power-on even when replacing an older command in place.
      std::swap(*same, queued);
      same = &queued;
    }
  }
  // A command queued again keeps its one entry with the newest values, so the backlog stays bounded
  if (same != nullptr && merge_args(same->args, args)) {
    same->requires_profile = requires_profile;
    same->failures = 0;
    return true;
  }
  Query query{.cmd = cmd, .args = {}, .requires_profile = requires_profile};
  query.args.resize(args.size());
  std::copy(args.begin(), args.end(), query.args.begin());
  if (!this->query_queue_.push(query)) {
    ESP_LOGW(TAG, "Query queue full, dropping command 0x%04X", cmd);
    this->fail_command_(cmd);
    return false;
  }
  return true;
}

void DaikinMadoka::fail_command_(uint16_t cmd) {
  if (cmd == CMD_SET_OPERATION_MODE || cmd == CMD_SET_SETPOINT) {
    // Never start the unit with its old mode or target after a failed submission.
    for (auto &queued : this->query_queue_) {
      if (queued.cmd == CMD_SET_SETTING_STATUS && queued.args.size() == 3 && queued.args[2] == 1) {
        queued.args = {};
      }
    }
  }
}

void DaikinMadoka::send_next_query_() {
  // BLE being disabled resets the client without a disconnect event, so the queue stops here
  if (this->node_state != espbt::ClientState::ESTABLISHED) {
    this->check_link_();
    return;
  }
  // Every valid command carries arguments, including the two-byte GET selector.
  while (!this->query_queue_.empty() && this->query_queue_.front().args.empty()) {
    this->query_queue_.pop();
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
  Query &query = this->query_queue_.front();
  const uint16_t cmd = query.cmd;
  const bool is_set = (cmd & CMD_SET_FLAG) != 0;
  // A GET's reply may still be arriving when the next command goes out, so a SET resets only when none is
  if (is_set && !this->get_in_flight_) {
    this->assembler_.reset();
  }
  if (this->write_query_(query)) {
    this->query_queue_.pop();
    this->get_in_flight_ = !is_set;
    if (cmd == CMD_SET_SETTING_STATUS || cmd == CMD_SET_OPERATION_MODE) {
      // A mode change and its power-on share a single delayed read.
      this->set_timeout(POST_MODE_READ_TIMEOUT_ID, POST_MODE_READ_DELAY_MS, [this]() { this->update(); });
    }
  } else if (++query.failures >= 3) {
    this->query_queue_.pop();
    this->fail_command_(cmd);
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

#if ESPHOME_VERSION_CODE < VERSION_CODE(2027, 1, 0)
  esp_err_t err =
      esp_ble_gattc_write_char(this->parent_->get_gattc_if(), this->parent_->get_conn_id(), this->wwr_handle_,
                               msg_len + 1, frame.data(), ESP_GATT_WRITE_TYPE_NO_RSP, ESP_GATT_AUTH_REQ_NONE);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "[%s] Writing command 0x%04X failed, status=%d", this->parent_->address_str(), query.cmd, err);
    return false;
  }
  return true;
#else
  return this->parent_->write_char(this->wwr_handle_, frame.data(), msg_len + 1);
#endif
}

void DaikinMadoka::update_mode_from_status_() {
  if (!this->power_known_) {
    return;
  }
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

  switch (message_function_id(msg)) {
    case CMD_GET_SETTING_STATUS: {
      if (auto value = find_arg(msg, 0x20); value.size() == 1 && value[0] <= 1) {
        this->power_known_ = true;
        this->power_on_ = value[0] == 1;
        this->update_mode_from_status_();
      } else {
        this->power_known_ = false;
        this->power_on_ = false;
      }
      break;
    }
    case CMD_GET_OPERATION_MODE: {
      if (auto value = find_arg(msg, 0x20); value.size() == 1 && value[0] < DEVICE_MODES.size()) {
        this->device_mode_ = value[0];
        this->update_mode_from_status_();
      } else {
        this->device_mode_ = 0xFF;
        this->fan_mode.reset();
      }
      break;
    }
    case CMD_GET_SETPOINT: {
#ifdef USE_DAIKIN_MADOKA_ADAPTIVE_SETPOINTS
      if (this->adaptive_setpoints_) {
        this->set_profile_(SetpointConfig::from_reply(msg, this->heat_, this->cool_));
        this->refresh_climate_targets_();
        this->set_timeout(SETPOINT_TIMEOUT_ID, DAIKIN_MADOKA_SETPOINT_EXPIRY_MS,
                          [this]() { this->clear_setpoints_(); });
      } else
#endif
      {
        if (auto high = find_arg(msg, 0x20); high.size() == 2) {
          this->target_temperature_high = decode_setpoint(high);
        }
        if (auto low = find_arg(msg, 0x21); low.size() == 2) {
          this->target_temperature_low = decode_setpoint(low);
        }
      }
      break;
    }
    case CMD_GET_FAN_SPEED: {
      this->fan_mode.reset();
      // When the operation-mode reply is missing, a shared speed is still unambiguous.
      if (this->device_mode_ >= DEVICE_MODES.size()) {
        const auto cool = find_arg(msg, 0x20), heat = find_arg(msg, 0x21);
        if (cool.size() != 1 || heat.size() != 1 || cool[0] != heat[0]) {
          break;
        }
      }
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
      this->current_temperature = decode_room_temperature(find_arg(msg, 0x40));
      this->cancel_timeout(PUBLISH_TIMEOUT_ID);
      this->publish_state();
      return;
    }
    default:
      return;
  }
  this->set_timeout(PUBLISH_TIMEOUT_ID, PUBLISH_DELAY_MS, [this]() { this->publish_state(); });
}

}  // namespace esphome::daikin_madoka

#endif
