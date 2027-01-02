#include "daikin_madoka.h"

#include <algorithm>
#include <cinttypes>
#ifdef USE_DAIKIN_MADOKA_LAYOUT_PREFERENCES
#include "esphome/core/application.h"
#ifdef USE_OTA
#include "esphome/components/ota/ota_backend.h"
#endif
#endif
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#ifdef USE_ESP32

namespace esphome::daikin_madoka {

using namespace esphome::climate;

ESPHOME_LOG_TAG(TAG, "daikin_madoka");

static constexpr uint16_t CMD_GET_SETTING_STATUS = 0x0020;
static constexpr uint16_t CMD_GET_OPERATION_MODE = 0x0030;
static constexpr uint16_t CMD_GET_SETPOINT = 0x0040;
static constexpr uint16_t CMD_GET_FAN_SPEED = 0x0050;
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
  QueryArgs setpoint_args;
  auto low = call.get_target_temperature_low();
  auto high = call.get_target_temperature_high();
  bool requires_profile = false;
#ifdef USE_DAIKIN_MADOKA_ADAPTIVE_SETPOINTS
  if (this->adaptive_setpoints_) {
    if (this->single_target_) {
      const auto mode = mode_opt.value_or(this->mode);
      (mode == CLIMATE_MODE_HEAT ? low : high) = call.get_target_temperature();
    }
    // Heat and Cool can remember crossed targets. Even a mode-only switch to
    // Heat/Cool must check the pair that will be in effect when it starts.
    if (low || high || mode_opt == CLIMATE_MODE_HEAT_COOL) {
      if (auto encoded = this->encode_setpoints_(low, high, mode_opt)) {
        setpoint_args = *encoded;
      } else {
        // The rejected target must neither start the unit nor prevent OFF or a fan change.
        const bool unsupported = this->setpoints_.is_unsupported(this->heat_, this->cool_);
        if (this->setpoints_.profile != TargetProfile::TARGET_PROFILE_UNKNOWN &&
            ((low && low != this->heat_ && std::floor(*low) != *low) ||
             (high && high != this->cool_ && std::floor(*high) != *high))) {
          ESP_LOGW(TAG, "New targets must use whole degrees Celsius");
        }
        if (mode_opt && mode_opt != CLIMATE_MODE_OFF) {
          if (unsupported) {
            ESP_LOGW(TAG, "Unsupported setpoint profile, skipping requested mode and power-on");
          } else {
            ESP_LOGW(TAG, "Invalid or stale target, skipping requested mode and power-on");
          }
          mode_opt.reset();
        } else if (unsupported) {
          ESP_LOGW(TAG, "Unsupported setpoint profile, ignoring target");
        } else {
          ESP_LOGW(TAG, "Invalid target or missing setpoint profile");
        }
        this->publish_state();
      }
    }
    // A repeated start can arrive after the target left the queue but before its readback.
    requires_profile = !setpoint_args.empty() || mode_opt == CLIMATE_MODE_HEAT_COOL ||
                       ((this->submitted_heat_ || this->submitted_cool_) && this->query_queue_.has_dependent_start());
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

  bool start_after_target = false;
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
        if (this->enqueue_query_(CMD_SET_OPERATION_MODE, std::array<uint8_t, 3>{0x20, 0x01, device_mode},
                                 requires_profile)) {
          if (requires_profile && !setpoint_args.empty()) {
            start_after_target = true;
          } else {
            this->enqueue_query_(CMD_SET_SETTING_STATUS, std::array<uint8_t, 3>{0x20, 0x01, 1}, requires_profile);
          }
        }
      }
    }
  }
  if (!setpoint_args.empty()) {
    const bool queued = this->enqueue_query_(CMD_SET_SETPOINT, setpoint_args, requires_profile);
    if (queued && start_after_target) {
      this->enqueue_query_(CMD_SET_SETTING_STATUS, std::array<uint8_t, 3>{0x20, 0x01, 1}, true);
    }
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

#ifdef USE_DAIKIN_MADOKA_ADAPTIVE_SETPOINTS
void DaikinMadoka::enable_adaptive_setpoints() {
  this->adaptive_setpoints_ = true;
  this->add_on_control_callback([this](ClimateCall &call) {
    if (this->single_target_) {
      const auto target = call.get_target_temperature();
      if (!call.get_target_temperature_low() && !call.get_target_temperature_high() &&
          (!target || std::isfinite(*target))) {
        return;
      }
      call.set_target_temperature(std::nullopt);
      call.set_target_temperature_low(std::nullopt);
      call.set_target_temperature_high(std::nullopt);
      if (call.get_mode() && call.get_mode() != CLIMATE_MODE_OFF) {
        call.set_mode(std::nullopt);
        ESP_LOGW(TAG, "Invalid target, skipping requested mode and power-on");
      } else {
        ESP_LOGW(TAG, "Ignoring invalid or non-finite target temperature");
      }
      return;
    }
    const auto result = this->setpoints_.normalize_range(call, this->heat_, this->cool_);
    if (result == RangeResult::RANGE_RESULT_SUPPRESSED_START) {
      if (this->setpoints_.is_unsupported(this->heat_, this->cool_)) {
        ESP_LOGW(TAG, "Unsupported setpoint profile, skipping requested mode and power-on");
      } else {
        ESP_LOGW(TAG, "Invalid target, skipping requested mode and power-on");
      }
    } else if (result == RangeResult::RANGE_RESULT_INVALID_TARGET) {
      ESP_LOGW(TAG, "Ignoring non-finite target temperature");
    }
  });
}

// The driver creates these records with append_setpoint(). Each carries one two-byte value.
static void for_each_setpoint(std::span<const uint8_t> args, auto &&apply) {
  for (size_t i = 0; i + 4 <= args.size(); i += 4) {
    apply(args[i], decode_setpoint(args.subspan(i + 2, 2)));
  }
}

void DaikinMadoka::record_write_(const Query &query) {
  // Allow the immediate poll and the two-second follow-up to report an old value.
  // Each field has its own deadline so editing one cannot prolong another.
  static constexpr uint32_t CONFIRMATION_TIMEOUT_MS = 5000;
  auto remember = [this](auto &field, auto value, uint32_t id) {
    field = value;
    this->set_timeout(id, CONFIRMATION_TIMEOUT_MS, [&field]() { field.reset(); });
  };
  if (query.cmd == CMD_SET_OPERATION_MODE) {
    remember(this->submitted_mode_, DEVICE_MODES[query.args[2]], SUBMITTED_MODE_TIMEOUT_ID);
  } else if (query.cmd == CMD_SET_SETPOINT) {
    for_each_setpoint(query.args, [&](uint8_t tag, float value) {
      if (tag == 0x21) {
        remember(this->submitted_heat_, value, SUBMITTED_HEAT_TIMEOUT_ID);
      } else {
        remember(this->submitted_cool_, value, SUBMITTED_COOL_TIMEOUT_ID);
      }
    });
  } else if (query.cmd == CMD_SET_SETTING_STATUS && query.args[2] == 0) {
    this->submitted_mode_.reset();
    this->cancel_timeout(SUBMITTED_MODE_TIMEOUT_ID);
  }
}

std::optional<QueryArgs> DaikinMadoka::encode_setpoints_(std::optional<float> low, std::optional<float> high,
                                                         std::optional<ClimateMode> requested_mode) {
  if (!this->layout_matches_()) {
    return std::nullopt;
  }
  float heat = this->heat_;
  float cool = this->cool_;
  // OFF may replace a power-on behind a queued target. Validate against the mode
  // in effect for that write, leaving the independent OFF command intact.
  const bool changing_mode = requested_mode && requested_mode != CLIMATE_MODE_OFF;
  auto mode = changing_mode ? *requested_mode : this->submitted_mode_.value_or(this->mode);
  // Consecutive edits can straddle a BLE write. Include both submitted and queued
  // changes in range validation, but publish only the controller's actual replies.
  if (this->setpoints_.profile == TargetProfile::TARGET_PROFILE_INDEPENDENT) {
    heat = this->submitted_heat_.value_or(heat);
    cool = this->submitted_cool_.value_or(cool);
    for (const auto &query : this->query_queue_) {
      if (query.cmd == CMD_SET_OPERATION_MODE && !changing_mode && query.args.size() == 3) {
        mode = DEVICE_MODES[query.args[2]];
      } else if (query.cmd == CMD_SET_SETPOINT) {
        for_each_setpoint(query.args, [&](uint8_t tag, float value) { (tag == 0x21 ? heat : cool) = value; });
      }
    }
    // A range editor echoes the published bound. Until readback, a revert looks identical.
    auto drop_echo = [range = low && high](std::optional<float> &bound, float published, float pending) {
      if (bound == published && (range || std::floor(published) != published)) {
        if (pending != published) {
          ESP_LOGD(TAG, "Ignoring echoed target %.2f while %.2f is pending", published, pending);
        }
        bound.reset();
      }
    };
    drop_echo(low, this->heat_, heat);
    drop_echo(high, this->cool_, cool);
  }
  return this->setpoints_.encode(low, high, heat, cool, mode == CLIMATE_MODE_HEAT_COOL);
}

void DaikinMadoka::set_profile_(const SetpointConfig &profile) {
  const bool changed = !(this->setpoints_ == profile);
  if (changed || profile.profile == TargetProfile::TARGET_PROFILE_UNKNOWN) {
    this->submitted_heat_.reset();
    this->submitted_cool_.reset();
    this->submitted_mode_.reset();
    this->cancel_timeout(SUBMITTED_HEAT_TIMEOUT_ID);
    this->cancel_timeout(SUBMITTED_COOL_TIMEOUT_ID);
    this->cancel_timeout(SUBMITTED_MODE_TIMEOUT_ID);
  } else {
    if (this->submitted_heat_ == this->heat_) {
      this->submitted_heat_.reset();
      this->cancel_timeout(SUBMITTED_HEAT_TIMEOUT_ID);
    }
    if (this->submitted_cool_ == this->cool_) {
      this->submitted_cool_.reset();
      this->cancel_timeout(SUBMITTED_COOL_TIMEOUT_ID);
    }
  }
  this->setpoints_ = profile;
  // Cancel writes based on the old profile before publishing to number automations.
  if (changed && this->query_queue_.cancel_profile()) {
    ESP_LOGW(TAG, "Setpoint profile changed or expired, cancelling dependent commands");
  }
#ifdef USE_DAIKIN_MADOKA_LAYOUT_PREFERENCES
  this->observe_layout_();
#endif
#ifdef USE_DAIKIN_MADOKA_TARGETS
  this->sync_targets_();
#else
  this->target_temperature_low = this->heat_;
  this->target_temperature_high = this->cool_;
#endif
}

void DaikinMadoka::clear_setpoints_() {
  this->heat_ = this->cool_ = NAN;
  this->set_profile_({});
}
#endif

#ifdef USE_DAIKIN_MADOKA_LAYOUT_PREFERENCES
static constexpr uint8_t SINGLE = 1;
static constexpr uint8_t DUAL = 2;

void DaikinMadoka::setup() {
  if (this->auto_target_number_ == nullptr) {
    return;
  }
  // The API discovers climate features and entities together. Select both
  // before setup completes, using this climate's own persistent key.
  static constexpr uint32_t LAYOUT_PREFERENCE = 0x4D444B01U;
  this->layout_pref_ = this->make_entity_preference<uint8_t>(LAYOUT_PREFERENCE, true);
  uint8_t saved;
  if (!this->layout_pref_.load(&saved) || (saved != SINGLE && saved != DUAL)) {
    saved = this->initial_independent_ ? DUAL : SINGLE;
  }
  this->single_target_ = saved == SINGLE;
  if (this->single_target_) {
    this->heat_target_number_->set_internal(true);
    this->cool_target_number_->set_internal(true);
  } else {
    this->auto_target_number_->set_internal(true);
  }
}

bool DaikinMadoka::layout_matches_() const {
  const auto profile = this->setpoints_.profile;
  return this->auto_target_number_ == nullptr ||
         (profile != TargetProfile::TARGET_PROFILE_UNKNOWN &&
          this->single_target_ == (profile != TargetProfile::TARGET_PROFILE_INDEPENDENT));
}

void DaikinMadoka::observe_layout_() {
  if (this->setpoints_.profile == TargetProfile::TARGET_PROFILE_UNKNOWN || this->layout_matches_()) {
    if (this->layout_confirmations_ != 0) {
      this->layout_confirmations_ = 0;
      this->cancel_timeout(LAYOUT_TIMEOUT_ID);
    }
    return;
  }
  // A transient or incomplete reply must never restart the node. A return to
  // the current layout cancels the grace period, as do expiry and disconnect.
  static constexpr uint8_t REQUIRED_REPORTS = 3;
  if (this->layout_confirmations_ >= REQUIRED_REPORTS) {
    return;
  }
  if (++this->layout_confirmations_ < REQUIRED_REPORTS) {
    return;
  }
  this->set_timeout(LAYOUT_TIMEOUT_ID, 2000, [this]() {
    this->layout_confirmations_ = 0;
    if (!App.is_setup_complete() || this->node_state != espbt::ClientState::ESTABLISHED ||
        !this->parent_->connected() || this->query_cooldown_ || this->poll_pending_ ||
        this->query_queue_.has_pending() || this->setpoints_.profile == TargetProfile::TARGET_PROFILE_UNKNOWN ||
        this->layout_matches_()) {
      ESP_LOGD(TAG, "Postponing target discovery until the controller is ready");
      return;
    }
#ifdef USE_OTA
    ota::UpdateLock guard;
    if (!guard.try_acquire()) {
      ESP_LOGD(TAG, "Postponing target discovery during OTA");
      return;
    }
#endif
    const uint8_t desired = this->single_target_ ? DUAL : SINGLE;
    uint8_t check;
    if (!this->layout_pref_.save(&desired) || !this->layout_pref_.sync() || !this->layout_pref_.load(&check) ||
        check != desired) {
      ESP_LOGW(TAG, "Cannot persist the target layout, postponing restart");
      return;
    }
    ESP_LOGI(TAG, "Target layout changed, restarting to refresh discovery");
    App.safe_reboot();
  });
}

#endif

#ifdef USE_DAIKIN_MADOKA_TARGETS
void DaikinMadoka::sync_targets_() {
  const bool matches = this->layout_matches_();
  auto sync = [ready = matches && this->setpoints_.profile != TargetProfile::TARGET_PROFILE_UNKNOWN](
                  number::Number *control, float value) {
    if (control == nullptr) {
      return;
    }
    if (ready) {
      if (!control->has_state() || control->state != value) {
        control->publish_state(value);
      }
    } else if (control->has_state()) {
      control->publish_state(NAN);
      control->set_has_state(false);
    }
  };
#ifdef USE_DAIKIN_MADOKA_LAYOUT_PREFERENCES
  if (this->single_target_) {
    this->target_temperature = matches ? (this->mode == CLIMATE_MODE_HEAT ? this->heat_ : this->cool_) : NAN;
    sync(this->auto_target_number_, this->target_temperature);
    return;
  }
#endif
  this->target_temperature_low = matches ? this->heat_ : NAN;
  this->target_temperature_high = matches ? this->cool_ : NAN;
  sync(this->heat_target_number_, this->heat_);
  sync(this->cool_target_number_, this->cool_);
}

void DaikinMadoka::set_target(number::Number *entity, float value) {
  if (this->node_state != espbt::ClientState::ESTABLISHED || !this->parent_->connected()) {
    ESP_LOGW(TAG, "Disconnected, ignoring target change");
    return;
  }
  // Route number edits through the same validation, command queue and readback
  // as climate edits. A hidden number may still be addressed by an automation.
  auto call = this->make_call();
#ifdef USE_DAIKIN_MADOKA_LAYOUT_PREFERENCES
  if (this->single_target_ && entity == this->auto_target_number_) {
    call.set_target_temperature(value).perform();
    return;
  }
#endif
  if (!this->single_target_ && entity == this->heat_target_number_) {
    call.set_target_temperature_low(value).perform();
  } else if (!this->single_target_ && entity == this->cool_target_number_) {
    call.set_target_temperature_high(value).perform();
  } else {
    ESP_LOGW(TAG, "Ignoring an inactive target control");
  }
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
#ifdef USE_DAIKIN_MADOKA_ADAPTIVE_SETPOINTS
      if (this->adaptive_setpoints_) {
        this->cancel_timeout(SETPOINT_TIMEOUT_ID);
        this->clear_setpoints_();
      }
#endif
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
    case ESP_GATTC_DISCONNECT_EVT: {
      this->cancel_timeout(POST_MODE_READ_TIMEOUT_ID);
      this->notify_handle_ = 0;
      this->wwr_handle_ = 0;
#ifdef USE_DAIKIN_MADOKA_ADAPTIVE_SETPOINTS
      this->cancel_timeout(SETPOINT_TIMEOUT_ID);
      this->clear_setpoints_();
#else
      this->target_temperature_high = NAN;
      this->target_temperature_low = NAN;
#endif
      this->current_temperature = NAN;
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

bool DaikinMadoka::enqueue_query_(uint16_t cmd, std::span<const uint8_t> args, bool requires_profile) {
  if (!this->query_queue_.enqueue(cmd, args, requires_profile)) {
    ESP_LOGW(TAG, "Failed to queue command 0x%04X", cmd);
    return false;
  }
  return true;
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
  if (!this->query_queue_.has_pending()) {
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
  if (this->write_query_(query)) {
#ifdef USE_DAIKIN_MADOKA_ADAPTIVE_SETPOINTS
    if (this->adaptive_setpoints_ && is_set) {
      this->record_write_(query);
    }
#endif
    this->query_queue_.pop();
    this->get_in_flight_ = !is_set;
    if (cmd == CMD_SET_SETTING_STATUS || cmd == CMD_SET_OPERATION_MODE) {
      // The first poll can still report the old mode. Read once more after the last write.
      this->set_timeout(POST_MODE_READ_TIMEOUT_ID, POST_MODE_READ_DELAY_MS, [this]() { this->update(); });
    }
  } else if (this->query_queue_.write_failed()) {
    ESP_LOGW(TAG, "Dropping adaptive command 0x%04X after three failed writes, cancelling power-on", cmd);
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
  if (!this->power_on_) {
    this->mode = CLIMATE_MODE_OFF;
  } else if (this->device_mode_ < DEVICE_MODES.size()) {
    this->mode = DEVICE_MODES[this->device_mode_];
  }
#ifdef USE_DAIKIN_MADOKA_LAYOUT_PREFERENCES
  if (this->single_target_) {
    this->sync_targets_();
  }
#endif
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
#ifdef USE_DAIKIN_MADOKA_ADAPTIVE_SETPOINTS
        if (this->device_mode_ < DEVICE_MODES.size() && this->submitted_mode_ == this->mode) {
          this->submitted_mode_.reset();
          this->cancel_timeout(SUBMITTED_MODE_TIMEOUT_ID);
        }
#endif
      }
      break;
    }
    case CMD_GET_SETPOINT: {
#ifdef USE_DAIKIN_MADOKA_ADAPTIVE_SETPOINTS
      if (this->adaptive_setpoints_) {
        this->set_profile_(SetpointConfig::from_reply(msg, this->heat_, this->cool_));
        this->set_timeout(SETPOINT_TIMEOUT_ID, SETPOINT_EXPIRY_MS, [this]() {
          this->clear_setpoints_();
          this->publish_state();
        });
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

}  // namespace esphome::daikin_madoka

#endif
