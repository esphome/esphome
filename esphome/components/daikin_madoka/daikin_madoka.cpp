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
#ifdef USE_DAIKIN_MADOKA_HOURS
static constexpr uint16_t CMD_GET_HOURS = 0x0112;
static constexpr uint16_t CMD_REQUEST_HOURS = 0x4112;
#endif

// Indexed by the device's operation mode byte
static constexpr std::array<ClimateMode, 5> DEVICE_MODES{CLIMATE_MODE_FAN_ONLY, CLIMATE_MODE_DRY,
                                                         CLIMATE_MODE_HEAT_COOL, CLIMATE_MODE_COOL, CLIMATE_MODE_HEAT};
static constexpr uint8_t DEVICE_MODE_HEAT = 4;
// Publishes the parsed state when the poll's last reply, SENSOR_INFORMATION, does not arrive
static constexpr uint32_t PUBLISH_DELAY_MS = 800;
static constexpr uint32_t POST_MODE_READ_DELAY_MS = 2000;

void DaikinMadoka::dump_config() {
  LOG_CLIMATE(TAG, "Daikin Madoka Climate Controller", this);
#ifdef USE_DAIKIN_MADOKA_HOURS
  LOG_SUB_SENSORS(this);
#endif
}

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
#ifdef USE_DAIKIN_MADOKA_HOURS
    case CMD_REQUEST_HOURS:
#endif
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
#ifdef USE_DAIKIN_MADOKA_HOURS
      // The client has released its service cache. Reuse this link's subscription and retry budget.
      if (this->check_hours_link_()) {
        this->stop_hours_(true);
        this->start_hours_();
        this->update();
        break;
      }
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
#ifdef USE_DAIKIN_MADOKA_HOURS
    case ESP_GATTC_CLOSE_EVT:
      this->stop_hours_();
      break;
#endif
    case ESP_GATTC_DISCONNECT_EVT: {
#ifdef USE_DAIKIN_MADOKA_HOURS
      this->stop_hours_();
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
      if (!this->parent_->connected() || this->notify_handle_ == 0 ||
          param->reg_for_notify.handle != this->notify_handle_) {
        break;
      }
      if (param->reg_for_notify.status != ESP_GATT_OK) {
        this->fail_connection_(LOG_STR("Notify registration failed"));
        break;
      }
      this->node_state = espbt::ClientState::ESTABLISHED;
      this->status_clear_warning();
#ifdef USE_DAIKIN_MADOKA_HOURS
      this->start_hours_();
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
#ifdef USE_DAIKIN_MADOKA_HOURS
    this->stop_hours_();
#endif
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

void DaikinMadoka::send_next_query_() {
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
#ifdef USE_DAIKIN_MADOKA_HOURS
  // Each hours GET starts a separate batch. A stale tail can otherwise complete
  // the next response with a valid length but an old counter value.
  if (cmd == CMD_GET_HOURS)
    this->assembler_.reset();
#endif
  // Climate queries stay queued if the write fails.
  if (this->write_query_(query)) {
#ifdef USE_DAIKIN_MADOKA_HOURS
    if (cmd == CMD_REQUEST_HOURS) {
      this->hour_session_count_++;
    } else if (cmd == CMD_GET_HOURS && query.args.size() == 9) {
      this->hour_group_count_++;
    } else if (cmd == CMD_GET_HOURS && query.args.size() == 6) {
      // Only an empty response to a submitted single-counter probe can start a request.
      this->probed_hours_ |= 1U << (query.args[3] - 0x40);
    }
#endif
    this->query_queue_.pop();
    this->get_in_flight_ = !is_set;
    if (cmd == CMD_SET_SETTING_STATUS || cmd == CMD_SET_OPERATION_MODE) {
      // The first poll can still report the old mode. Read once more after the last write.
      this->set_timeout(POST_MODE_READ_TIMEOUT_ID, POST_MODE_READ_DELAY_MS, [this]() { this->update(); });
    }
  }
#ifdef USE_DAIKIN_MADOKA_HOURS
  else if (cmd == CMD_REQUEST_HOURS || cmd == CMD_GET_HOURS) {
    // The hours timers own all retries. A rejected write must still consume an attempt.
    this->query_queue_.pop();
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

#ifdef USE_DAIKIN_MADOKA_HOURS
// A valid first field can be followed by a truncated record. Do not advance the access sequence on a partial reply.
static bool has_complete_args(std::span<const uint8_t> msg) {
  size_t pos = MESSAGE_HEADER_SIZE;
  while (pos + 2 <= msg.size()) {
    const uint8_t len = msg[pos + 1];
    pos += 2 + (len == EMPTY_ARG_LENGTH ? 0 : len);
  }
  return pos == msg.size();
}
#endif

void DaikinMadoka::parse_cb_(std::span<const uint8_t> msg) {
  if (!is_valid_message(msg)) {
    ESP_LOGW(TAG, "Discarding message: invalid length");
    return;
  }

  ESP_LOGV(TAG, "Parsing message. ID: 0x%04X, len: %u", message_function_id(msg), msg.size());
  ESP_LOGV_HEX(TAG, msg.data(), msg.size(), 256, "%s");

  switch (message_function_id(msg)) {
#ifdef USE_DAIKIN_MADOKA_HOURS
    case CMD_REQUEST_HOURS:
    case CMD_GET_HOURS:
      if (this->check_hours_link_())
        this->receive_hours_(msg);
      return;
#endif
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
#ifdef USE_DAIKIN_MADOKA_HOURS
      if (this->hours_active_ && value[0] <= 5 && has_complete_args(msg))
        this->hour_warmup_finished_ = true;
#endif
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

#ifdef USE_DAIKIN_MADOKA_HOURS
static constexpr uint32_t HOURS_REFRESH_MS = 3600000;
static constexpr uint32_t HOURS_RECHECK_MS = 300000;
static constexpr std::array<uint32_t, 2> HOURS_RETRY_DELAYS_MS{30000, 90000};
static constexpr size_t MAX_HOUR_REQUESTS = 1 + HOURS_RETRY_DELAYS_MS.size();

bool DaikinMadoka::check_hours_link_() {
  // Disabling Bluetooth can skip the disconnect event.
  if (this->hours_active_ && (this->node_state != espbt::ClientState::ESTABLISHED || !this->parent_->connected()))
    this->stop_hours_();
  return this->hours_active_;
}

bool DaikinMadoka::hours_busy_() const {
  return this->query_cooldown_ || this->poll_pending_ || !this->query_queue_.empty();
}

void DaikinMadoka::start_hours_() {
  if (this->hours_active_ || (!this->indoor_hours_sensor_ && !this->fan_hours_sensor_ && !this->power_hours_sensor_))
    return;
  this->hours_active_ = true;
  if (this->hour_request_enabled_) {
    // The first climate poll can be incomplete. Give models without a fan reply a way past this wait.
    this->set_timeout(HOURS_WARMUP_ID, 65000, [this]() { this->hour_warmup_finished_ = true; });
  }
  if (this->hour_request_attempts_ != 0) {
    this->schedule_hours_group_(0, 300);
    this->schedule_hour_retry_();
    return;
  }
  for (uint8_t i = 0; i < HOUR_COUNT; i++) {
    if (this->sub_sensors_[i] != nullptr)
      this->schedule_hour_(i, 0, this->hours_start_delay_ms_ + 2300 * i);
  }
}

void DaikinMadoka::stop_hours_(bool reauth) {
  if (!this->hours_active_)
    return;
  this->hours_active_ = false;
  this->cancel_timeout(HOURS_WARMUP_ID);
  this->cancel_timeout(HOURS_ACCESS_ID);
  this->cancel_timeout(HOURS_GROUP_ID);
  this->hour_warmup_finished_ = false;
  this->empty_hour_reply_ = false;
  this->probed_hours_ = 0;
  this->pending_hours_ = 0;
  if (!reauth) {
    this->hour_access_confirmed_ = false;
    this->hour_request_attempts_ = 0;
  }
  for (uint8_t i = 0; i < HOUR_COUNT; i++) {
    this->cancel_timeout(HOURS_READ_ID + i);
    this->cancel_timeout(HOURS_EXPIRE_ID + i);
    PUBLISH_STATE(this->sub_sensors_[i], NAN);
  }
}

void DaikinMadoka::schedule_hour_(uint8_t index, uint8_t step, uint32_t delay_ms) {
  this->set_timeout(HOURS_READ_ID + index, delay_ms, [this, index, step]() {
    if (!this->check_hours_link_())
      return;
    if (this->hours_busy_() || (this->hour_request_enabled_ && !this->hour_warmup_finished_)) {
      this->schedule_hour_(index, step, 500);
      return;
    }
    // Try ordinary GETs first. Silence alone never authorizes a write.
    if (step == 2 && this->hour_request_enabled_ && this->empty_hour_reply_ && !this->hour_access_confirmed_) {
      for (uint8_t i = 0; i < HOUR_COUNT; i++)
        this->cancel_timeout(HOURS_READ_ID + i);
      this->request_hour_access_();
      return;
    }
    // Try the same selector twice, then an empty selector, then the whole unit.
    static constexpr std::array<uint32_t, 4> DELAYS_MS{1500, 6800, 8300, HOURS_RECHECK_MS};
    const uint8_t tag = 0x40 + index;
    if (step < 2) {
      this->enqueue_query_(CMD_GET_HOURS, std::array<uint8_t, 6>{2, 1, 0, tag, 1, 0});
    } else if (step == 2) {
      this->enqueue_query_(CMD_GET_HOURS, std::array<uint8_t, 5>{2, 1, 0, tag, 0});
    } else {
      this->enqueue_query_(CMD_GET_HOURS, std::array<uint8_t, 3>{2, 1, 0});
    }
    this->send_next_query_();
    this->schedule_hour_(index, (step + 1) % DELAYS_MS.size(), DELAYS_MS[step]);
  });
}

void DaikinMadoka::schedule_hour_retry_() {
  if (this->hour_access_confirmed_ || this->hour_request_attempts_ == 0)
    return;
  if (this->hour_request_attempts_ >= MAX_HOUR_REQUESTS) {
    this->set_timeout(HOURS_ACCESS_ID, 30000, [this]() {
      if (this->check_hours_link_()) {
        ESP_LOGW(TAG, "Operating hours access unconfirmed after %u attempts, continuing reads only",
                 this->hour_request_attempts_);
      }
    });
  } else {
    this->set_timeout(HOURS_ACCESS_ID, HOURS_RETRY_DELAYS_MS[this->hour_request_attempts_ - 1],
                      [this]() { this->request_hour_access_(); });
  }
}

void DaikinMadoka::confirm_hour_access_() {
  if (!this->hour_access_confirmed_) {
    this->hour_access_confirmed_ = true;
    this->cancel_timeout(HOURS_ACCESS_ID);
  }
}

void DaikinMadoka::request_hour_access_() {
  if (!this->hour_request_enabled_ || this->hour_access_confirmed_ ||
      this->hour_request_attempts_ >= MAX_HOUR_REQUESTS || !this->check_hours_link_())
    return;
  if (!this->hour_warmup_finished_ || this->hours_busy_()) {
    this->set_timeout(HOURS_ACCESS_ID, 500, [this]() { this->request_hour_access_(); });
    return;
  }
  // An idle queue submits immediately, so no old request can escape cancellation after a late reply.
  this->hour_request_attempts_++;
  ESP_LOGD(TAG, "Requesting operating hours, attempt %u", this->hour_request_attempts_);
  this->enqueue_query_(CMD_REQUEST_HOURS, std::array<uint8_t, 3>{0xFE, 1, 1});
  this->send_next_query_();
  this->schedule_hours_group_(0, 300);
  this->schedule_hour_retry_();
}

void DaikinMadoka::schedule_hours_group_(uint8_t step, uint32_t delay_ms) {
  this->set_timeout(HOURS_GROUP_ID, delay_ms, [this, step]() {
    if (!this->check_hours_link_())
      return;
    if (this->hours_busy_()) {
      this->schedule_hours_group_(step, 500);
      return;
    }
    if (step == 0) {
      for (uint8_t i = 0; i < HOUR_COUNT; i++) {
        if (this->sub_sensors_[i] != nullptr)
          this->pending_hours_ |= 1U << i;
      }
    }
    this->enqueue_query_(CMD_GET_HOURS, std::array<uint8_t, 9>{2, 1, 0, 0x40, 0, 0x41, 0, 0x42, 0});
    this->send_next_query_();
    // Some units need several replies to supply all the fields. Keep reading even after the last access attempt.
    static constexpr std::array<uint32_t, 6> DELAYS_MS{1500, 5000, 1500, 10000, 1500, HOURS_RECHECK_MS};
    this->schedule_hours_group_((step + 1) % DELAYS_MS.size(), DELAYS_MS[step]);
  });
}

void DaikinMadoka::receive_hours_(std::span<const uint8_t> msg) {
  if (!has_complete_args(msg)) {
    ESP_LOGW(TAG, "Discarding truncated operating hours reply");
    return;
  }
  if (message_function_id(msg) == CMD_REQUEST_HOURS) {
    this->hour_ack_count_++;
    if (this->hour_request_attempts_ != 0)
      this->confirm_hour_access_();
    return;
  }
  // Controllers requiring access return both an empty unit number and an empty counter.
  if (msg.size() == 8 && msg[4] == 2 && msg[5] == 0 && msg[6] >= 0x40 && msg[6] <= 0x42 && msg[7] == 0 &&
      (this->probed_hours_ & (1U << (msg[6] - 0x40)))) {
    this->hour_empty_count_++;
    this->empty_hour_reply_ = true;
    return;
  }
  const auto unit = find_arg(msg, 2);
  if (unit.size() != 1 || unit[0] != 0)
    return;
  for (uint8_t i = 0; i < HOUR_COUNT; i++) {
    const auto value = find_arg(msg, 0x40 + i);
    // Ignore unavailable values such as 0xFFFFFFFF, and keep only exact 24-bit totals.
    if (value.size() != 4 || value[3] != 0)
      continue;
    // Even one valid counter proves access if the acknowledgement was lost.
    this->confirm_hour_access_();
    auto *counter = this->sub_sensors_[i];
    if (counter == nullptr)
      continue;
    this->hour_valid_count_++;
    counter->publish_state(static_cast<float>(encode_value_le<uint32_t>(value.data())));
    this->set_timeout(HOURS_EXPIRE_ID + i, 3 * HOURS_REFRESH_MS, [counter]() { counter->publish_state(NAN); });
    if (this->hour_request_attempts_ == 0) {
      this->schedule_hour_(i, 0, HOURS_REFRESH_MS);
    } else if (this->pending_hours_ & (1U << i)) {
      this->pending_hours_ &= ~(1U << i);
      if (this->pending_hours_ == 0)
        this->schedule_hours_group_(0, HOURS_REFRESH_MS);
    }
  }
}
#endif

}  // namespace esphome::daikin_madoka

#endif
