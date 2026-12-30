#include "mitsubishi_cn105.h"
#include "esphome/core/progmem.h"

#include <algorithm>
#include <array>
#include <cmath>
#include "mitsubishi_cn105_properties.h"

namespace esphome::mitsubishi_cn105 {

ESPHOME_LOG_TAG(TAG, "mitsubishi_cn105.driver");

static constexpr uint32_t RESPONSE_TIMEOUT_MS = 2000;

static constexpr size_t REQUEST_PAYLOAD_LEN = 0x10;

static constexpr uint8_t PACKET_TYPE_CONNECT_REQUEST = 0x5A;
static constexpr uint8_t PACKET_TYPE_CONNECT_RESPONSE = 0x7A;
static constexpr std::array<uint8_t, 2> CONNECT_REQUEST_PAYLOAD = {0xCA, 0x01};

static constexpr uint8_t PACKET_TYPE_STATUS_REQUEST = 0x42;
static constexpr uint8_t PACKET_TYPE_STATUS_RESPONSE = 0x62;
static constexpr uint8_t STATUS_MSG_NONE = 0x00;
static constexpr uint8_t STATUS_MSG_SETTINGS = 0x02;
static constexpr uint8_t STATUS_MSG_ROOM_TEMPERATURE = 0x03;
static constexpr uint8_t STATUS_MSG_OPERATING_STATUS = 0x06;

static constexpr uint8_t PACKET_TYPE_WRITE_SETTINGS_REQUEST = 0x41;
static constexpr uint8_t PACKET_TYPE_WRITE_SETTINGS_RESPONSE = 0x61;

// After a power-off or a mode change that ends the run, 0x06 is read this often while the unit winds down.
static constexpr uint32_t WIND_DOWN_READ_INTERVAL_MS = 10000;

static constexpr uint8_t checksum(const uint8_t *bytes, size_t length) {
  return static_cast<uint8_t>(0xFC - sum_bytes(bytes, length));
}

static void dump_buffer_vv(const char *prefix, const uint8_t *data, size_t len) {
  ESP_LOGVV_HEX(TAG, data, len, MAX_FRAME_SIZE, "%s (%zu): %s", prefix, len);
}

template<std::size_t PayloadSize>
static constexpr auto make_packet(uint8_t type, const std::array<uint8_t, PayloadSize> &payload) {
  const size_t full_len = PayloadSize + HEADER_LEN + 1;
  std::array<uint8_t, full_len> packet{PREAMBLE, type, HEADER_BYTE_1, HEADER_BYTE_2, static_cast<uint8_t>(PayloadSize)};
  std::copy_n(payload.begin(), PayloadSize, packet.begin() + HEADER_LEN);
  packet.back() = checksum(packet.data(), packet.size() - 1);
  return packet;
}

static constexpr auto CONNECT_PACKET = make_packet(PACKET_TYPE_CONNECT_REQUEST, CONNECT_REQUEST_PAYLOAD);
#ifdef USE_MITSUBISHI_CN105_INSTALLER_NUMBER
static constexpr uint8_t INSTALLER_RESTORE_MAX_ATTEMPTS = 3;

// Function pages: a command byte followed by 15 encoded settings. Support varies by indoor unit.
// https://github.com/SwiCago/HeatPump/blob/master/src/HeatPump.cpp (getFunctions/setFunctions).
static constexpr uint8_t FUNCTION_SETTINGS_PART1 = 0x20;
static constexpr uint8_t FUNCTION_SETTINGS_PART2 = 0x22;

// Zero is a sentinel: the command bytes at offsets 0 and 16 are never settings.
static uint8_t find_installer_setting(const std::array<std::array<uint8_t, 16>, 2> &pages, uint8_t code) {
  if (code < MIN_INSTALLER_FUNCTION || code > MAX_INSTALLER_FUNCTION)
    return 0;
  uint8_t found = 0;
  for (size_t page = 0; page < pages.size(); page++) {
    for (size_t i = 1; i < pages[page].size(); i++) {
      if (100 + (pages[page][i] >> 2) == code) {
        if (found != 0)
          return 0;  // Ambiguous, even if both entries have the same value.
        found = page * 16 + i;
      }
    }
  }
  return found;
}

bool MitsubishiCN105::request_installer_operation_() {
  // Accept one outstanding installer operation. update() starts it only between
  // UART transactions, after pending climate commands have been applied.
  if (!this->is_status_initialized() || this->installer_result_ == InstallerResult::INSTALLER_RESULT_PENDING ||
      this->installer_restore_pending_ || this->installer_restore_attempt_ != 0)
    return false;
  this->installer_function_ = 0;
  this->installer_result_ = InstallerResult::INSTALLER_RESULT_PENDING;
  return true;
}

optional<uint8_t> MitsubishiCN105::installer_setting(uint8_t code) const {
  if (!this->installer_pages_valid_ || this->installer_result_ == InstallerResult::INSTALLER_RESULT_PENDING)
    return nullopt;
  const uint8_t offset = find_installer_setting(this->installer_pages_, code);
  if (offset == 0)
    return nullopt;
  return this->installer_pages_[offset / 16][offset % 16] & 3;
}

bool MitsubishiCN105::prepare_installer_write_() {
  const uint8_t offset = find_installer_setting(this->installer_pages_, this->installer_function_);
  if (offset == 0)
    return false;
  this->installer_expected_pages_ = this->installer_pages_;
  this->installer_expected_pages_[offset / 16][offset % 16] =
      (this->installer_expected_pages_[offset / 16][offset % 16] & 0xFC) | this->installer_new_value_;
  this->installer_write_code_ = this->installer_pages_[offset / 16][0] - 1;
  return true;
}

void MitsubishiCN105::finish_installer_operation_() {
  if (this->installer_result_ == InstallerResult::INSTALLER_RESULT_PENDING)
    this->installer_result_ = InstallerResult::INSTALLER_RESULT_FAILED;
  this->installer_pages_valid_ = this->installer_result_ != InstallerResult::INSTALLER_RESULT_FAILED;
  // An installer page can time out while the unit is still reachable. A normal settings read
  // confirms the connection before attempting restoration or discarding the snapshot on reconnect.
  this->current_status_msg_type_ = STATUS_MSG_SETTINGS;
  this->status_update_wait_credit_ms_ = 0;
  this->set_state_(State::DEFERRED_STATUS_REQUEST);
}

#endif

void MitsubishiCN105::initialize() { this->set_state_(State::CONNECTING); }

bool MitsubishiCN105::update() {
  switch (this->state_) {
    case State::DEFERRED_STATUS_REQUEST:
      // Defer the next request to a later loop iteration; some units might not respond if a request is sent
      // immediately after a response. See https://github.com/esphome/esphome/issues/18099. No minimum RX-to-TX delay
      // is enforced.
      this->set_state_(State::UPDATING_STATUS);
      return false;

    case State::WAITING_FOR_SCHEDULED_STATUS_UPDATE:
      if (this->pending_updates_.any()) {
        this->status_update_wait_credit_ms_ =
            std::min(this->update_interval_ms_, get_loop_time_ms() - this->operation_start_ms_);
        this->set_state_(State::APPLYING_SETTINGS);
        // Publishes a hold started by the write
        return this->take_status_changed_();
      }
#ifdef USE_MITSUBISHI_CN105_INSTALLER_NUMBER
      if (this->installer_result_ == InstallerResult::INSTALLER_RESULT_PENDING && this->is_status_initialized()) {
        // Installer access can stop the indoor unit, as observed on tested hardware.
        // Preserve local climate settings for restoration afterward, including locally requested values.
        this->installer_saved_status_ = this->status_;
        this->installer_restore_pending_ = true;
        this->installer_read_received_ = false;
        this->installer_verify_ = false;
        this->installer_page1_valid_ = false;
        // Read both pages in the normal session before any installer write.
        this->installer_read_code_ = FUNCTION_SETTINGS_PART1;
        this->set_state_(State::STATE_READING_INSTALLER_SETTINGS);
        return false;
      }
#endif
      if (this->has_timed_out_(this->update_interval_ms_)) {
        this->set_state_(State::UPDATING_STATUS);
        return false;
      }
      break;

#ifdef USE_MITSUBISHI_CN105_INSTALLER_NUMBER
    case State::STATE_READING_INSTALLER_SETTINGS: {
      if (!this->installer_read_received_ && !this->has_timed_out_(RESPONSE_TIMEOUT_MS))
        break;
      const bool received = this->installer_read_received_;
      this->installer_read_received_ = false;
      this->reader_.reset();
      if (!received) {
        ESP_LOGW(TAG, "Function settings 0x%02X timed out", this->installer_read_code_);
      }

      // Remote room temperature uses a separate packet and can wait until the installer operation finishes.
      const bool climate_command_pending = this->has_pending_climate_settings_();
      if (this->installer_read_code_ == FUNCTION_SETTINGS_PART1) {
        this->installer_page1_valid_ = received;
        if (!this->installer_verify_ && climate_command_pending) {
          ESP_LOGW(TAG, "Installer operation cancelled: climate command pending");
          if (this->installer_pages_valid_)
            this->installer_result_ = InstallerResult::INSTALLER_RESULT_REFUSED;
          this->finish_installer_operation_();
          return false;
        }
        this->installer_read_code_ = FUNCTION_SETTINGS_PART2;
        this->send_packet_(make_packet(PACKET_TYPE_STATUS_REQUEST,
                                       std::array<uint8_t, REQUEST_PAYLOAD_LEN>{this->installer_read_code_}));
        return false;
      }

      const bool pages_valid = received && this->installer_page1_valid_;
      if (this->installer_verify_) {
        if (pages_valid && this->installer_pages_ == this->installer_expected_pages_) {
          this->installer_result_ = InstallerResult::INSTALLER_RESULT_VERIFIED;
          ESP_LOGI(TAG, "Verified function %u = %u; all other bytes unchanged", this->installer_function_,
                   this->installer_new_value_);
        } else {
          ESP_LOGE(TAG, "Installer write outcome unverified; inspect both pages before any further write");
        }
        this->finish_installer_operation_();
        return false;
      }

      if (pages_valid)
        this->installer_pages_ = this->installer_expected_pages_;

      if (this->installer_function_ != 0) {
        if (pages_valid && !climate_command_pending && this->prepare_installer_write_()) {
          this->set_state_(State::STATE_WRITING_INSTALLER_SETTINGS);
          return false;
        }
        ESP_LOGW(TAG,
                 "Installer write refused: missing or duplicate function, incomplete read, or pending climate command");
        if (pages_valid)
          this->installer_result_ = InstallerResult::INSTALLER_RESULT_REFUSED;
        this->finish_installer_operation_();
        return false;
      }

      if (pages_valid)
        this->installer_result_ = InstallerResult::INSTALLER_RESULT_READ;
      this->finish_installer_operation_();
      return false;
    }

    case State::STATE_WRITING_INSTALLER_SETTINGS:
      if (this->installer_read_received_ || this->has_timed_out_(RESPONSE_TIMEOUT_MS)) {
        if (!this->installer_read_received_) {
          ESP_LOGW(TAG, "Installer write ACK missing; reading back without retrying write");
        }
        this->installer_read_received_ = false;
        this->installer_verify_ = true;
        this->installer_page1_valid_ = false;
        this->installer_read_code_ = FUNCTION_SETTINGS_PART1;
        this->reader_.reset();
        this->set_state_(State::STATE_READING_INSTALLER_SETTINGS);
        return false;
      }
      break;

#endif

    case State::CONNECTING:
    case State::UPDATING_STATUS:
    case State::APPLYING_SETTINGS:
      if (this->has_timed_out_(RESPONSE_TIMEOUT_MS)) {
#ifdef USE_MITSUBISHI_CN105_INSTALLER_NUMBER
        if (this->state_ == State::APPLYING_SETTINGS && this->installer_restore_attempt_ != 0 &&
            this->installer_restore_attempt_ < INSTALLER_RESTORE_MAX_ATTEMPTS) {
          this->installer_restore_attempt_++;
          ESP_LOGW(TAG, "Climate restore ACK missing; retrying (%u/%u)", this->installer_restore_attempt_,
                   INSTALLER_RESTORE_MAX_ATTEMPTS);
          this->reader_.reset();
          this->apply_settings_();
          return this->take_status_changed_();
        }
#endif
        // Some units never answer 0x06: end the chain without reconnecting, and stop asking after a few misses.
        // A dead link is still caught by the next 0x02 timeout.
        if (this->state_ == State::UPDATING_STATUS && this->current_status_msg_type_ == STATUS_MSG_OPERATING_STATUS) {
          if (++this->operating_status_misses_ >= OPERATING_STATUS_MAX_MISSES) {
            ESP_LOGI(TAG, "No operating status response, climate action stays idle");
            this->wind_down_reads_ = 0;
          }
          this->reader_.reset();
          this->set_state_(State::STATUS_UPDATED);
          return this->take_status_changed_();
        }
        this->set_state_(State::READ_TIMEOUT);
        return false;
      }
      break;

    default:
      break;
  }

  bool changed = false;
  const auto handle = [this, &changed](const uint8_t *frame, size_t len) {
    const size_t len_without_checksum = len - 1;
    if (checksum(frame, len_without_checksum) != frame[len_without_checksum]) {
      dump_buffer_vv("RX invalid: checksum mismatch", frame, len);
      return false;
    }
    dump_buffer_vv("RX", frame, len);
    changed |= this->process_rx_packet_(frame[1], frame + HEADER_LEN, len_without_checksum - HEADER_LEN);
    return true;
  };
  if (!this->device_.read_frames(this->reader_, handle, get_loop_time_ms(), this->last_rx_ms_)) {
    ESP_LOGW(TAG, "UART read failed while data available");
  }
  return changed;
}

void MitsubishiCN105::set_state_(State new_state) {
  if (should_transition(this->state_, new_state)) {
    ESP_LOGV(TAG, "Did transition: %s -> %s", LOG_STR_ARG(state_to_string(this->state_)),
             LOG_STR_ARG(state_to_string(new_state)));
    this->state_ = new_state;
    this->did_transition_(new_state);
  } else {
    ESP_LOGV(TAG, "Ignoring unexpected transition %s -> %s", LOG_STR_ARG(state_to_string(this->state_)),
             LOG_STR_ARG(state_to_string(new_state)));
  }
}

bool MitsubishiCN105::should_transition(State from, State to) {
  switch (to) {
    case State::CONNECTING:
      return from == State::NOT_CONNECTED || from == State::READ_TIMEOUT;

    case State::CONNECTED:
      return from == State::CONNECTING;

    case State::UPDATING_STATUS:
      return from == State::DEFERRED_STATUS_REQUEST || from == State::WAITING_FOR_SCHEDULED_STATUS_UPDATE;

    case State::STATUS_UPDATED:
      return from == State::UPDATING_STATUS;

    case State::DEFERRED_STATUS_REQUEST:
#ifdef USE_MITSUBISHI_CN105_INSTALLER_NUMBER
      if (from == State::STATE_READING_INSTALLER_SETTINGS || from == State::APPLYING_SETTINGS)
        return true;
#endif
      return from == State::CONNECTED || from == State::STATUS_UPDATED;

    case State::SCHEDULE_NEXT_STATUS_UPDATE:
      return from == State::STATUS_UPDATED || from == State::SETTINGS_APPLIED;

    case State::WAITING_FOR_SCHEDULED_STATUS_UPDATE:
      return from == State::SCHEDULE_NEXT_STATUS_UPDATE;

    case State::APPLYING_SETTINGS:
      return from == State::WAITING_FOR_SCHEDULED_STATUS_UPDATE;

    case State::SETTINGS_APPLIED:
      return from == State::APPLYING_SETTINGS;

#ifdef USE_MITSUBISHI_CN105_INSTALLER_NUMBER
    case State::STATE_READING_INSTALLER_SETTINGS:
      return from == State::STATE_WRITING_INSTALLER_SETTINGS || from == State::WAITING_FOR_SCHEDULED_STATUS_UPDATE;

    case State::STATE_WRITING_INSTALLER_SETTINGS:
      return from == State::STATE_READING_INSTALLER_SETTINGS;

#endif
    case State::READ_TIMEOUT:
      return from == State::UPDATING_STATUS || from == State::APPLYING_SETTINGS || from == State::CONNECTING;

    case State::NOT_CONNECTED:
      return false;
  }
  return false;
}

void MitsubishiCN105::did_transition_(State to) {
  switch (to) {
    case State::CONNECTING:
      this->send_packet_(CONNECT_PACKET);
      break;

    case State::CONNECTED:
      this->current_status_msg_type_ = STATUS_MSG_SETTINGS;
      this->set_state_(State::DEFERRED_STATUS_REQUEST);
      break;

    case State::UPDATING_STATUS:
      this->update_status_();
      break;

    case State::STATUS_UPDATED: {
      // When present, pending settings are applied from WAITING_FOR_SCHEDULED_STATUS_UPDATE during the next update(),
      // deferring transmission to a later loop iteration; some units might not respond if a request is sent
      // immediately after a response, causing the request to time out.
      const bool should_apply_pending_settings = this->pending_updates_.any() && this->is_status_initialized();
      const uint8_t next_msg_type = this->next_status_msg_type_();
      if (!should_apply_pending_settings && next_msg_type != STATUS_MSG_NONE && this->should_request_telemetry_()) {
        this->current_status_msg_type_ = next_msg_type;
        this->set_state_(State::DEFERRED_STATUS_REQUEST);
        break;
      }
      if (next_msg_type == STATUS_MSG_NONE) {
        // The telemetry chain completed. An early refresh keeps the regular schedule and is spent until the next
        // regular read, so a flapping setting cannot cause more than one extra read per interval.
        if (this->is_telemetry_interval_elapsed_()) {
          this->last_telemetry_update_ms_ = get_loop_time_ms();
          this->has_telemetry_update_ = true;
          this->telemetry_refresh_ = TelemetryRefresh::TELEMETRY_REFRESH_NONE;
        } else if (this->telemetry_refresh_ == TelemetryRefresh::TELEMETRY_REFRESH_REQUESTED) {
          this->telemetry_refresh_ = TelemetryRefresh::TELEMETRY_REFRESH_SPENT;
        }
      }
      this->set_state_(State::SCHEDULE_NEXT_STATUS_UPDATE);
      break;
    }

    case State::SCHEDULE_NEXT_STATUS_UPDATE:
      this->operation_start_ms_ = get_loop_time_ms() - this->status_update_wait_credit_ms_;
      this->status_update_wait_credit_ms_ = 0;
      this->current_status_msg_type_ = STATUS_MSG_SETTINGS;
      this->set_state_(State::WAITING_FOR_SCHEDULED_STATUS_UPDATE);
      break;

#ifdef USE_MITSUBISHI_CN105_INSTALLER_NUMBER
    case State::STATE_READING_INSTALLER_SETTINGS:
      this->send_packet_(make_packet(PACKET_TYPE_STATUS_REQUEST,
                                     std::array<uint8_t, REQUEST_PAYLOAD_LEN>{this->installer_read_code_}));
      break;

    case State::STATE_WRITING_INSTALLER_SETTINGS: {
      auto payload = this->installer_write_code_ == FUNCTION_SETTINGS_PART1 - 1 ? this->installer_expected_pages_[0]
                                                                                : this->installer_expected_pages_[1];
      payload[0] = this->installer_write_code_;
      ESP_LOGI(TAG, "Writing function %u: %u", this->installer_function_, this->installer_new_value_);
      this->send_packet_(make_packet(PACKET_TYPE_WRITE_SETTINGS_REQUEST, payload));
      break;
    }

#endif

    case State::APPLYING_SETTINGS:
      this->apply_settings_();
      break;

    case State::SETTINGS_APPLIED:
#ifdef USE_MITSUBISHI_CN105_INSTALLER_NUMBER
      this->installer_restore_attempt_ = 0;
#endif
      this->set_state_(State::SCHEDULE_NEXT_STATUS_UPDATE);
      break;

    case State::READ_TIMEOUT:
#ifdef USE_MITSUBISHI_CN105_INSTALLER_NUMBER
      if (this->installer_restore_pending_ || this->installer_restore_attempt_ != 0) {
        // A controller at the unit may change its settings while we're disconnected.
        ESP_LOGW(TAG, "Discarding unconfirmed climate restoration on reconnect");
        this->installer_restore_failed_ = true;
        this->installer_restore_pending_ = false;
        this->installer_restore_attempt_ = 0;
      }
#endif
      this->reader_.reset();
      this->status_update_wait_credit_ms_ = 0;
      this->set_state_(State::CONNECTING);
      break;

    case State::NOT_CONNECTED:
    case State::DEFERRED_STATUS_REQUEST:
    case State::WAITING_FOR_SCHEDULED_STATUS_UPDATE:
      break;
  }
}

bool MitsubishiCN105::should_request_telemetry_() const {
  return this->is_telemetry_polling_enabled() && (this->is_refresh_due_() || this->is_telemetry_interval_elapsed_());
}

bool MitsubishiCN105::is_telemetry_interval_elapsed_() const {
  return !this->has_telemetry_update_ ||
         (get_loop_time_ms() - this->last_telemetry_update_ms_) >= this->telemetry_request_min_interval_ms_;
}

bool MitsubishiCN105::is_early_telemetry_refresh_() const {
  return this->is_refresh_due_() && !this->is_telemetry_interval_elapsed_();
}

// An early 0x06 read after a mode or power change, or the next read while the unit winds down.
bool MitsubishiCN105::is_refresh_due_() const {
  return this->telemetry_refresh_ == TelemetryRefresh::TELEMETRY_REFRESH_REQUESTED ||
         (this->wind_down_reads_ != 0 && (get_loop_time_ms() - this->wind_down_read_ms_) >= WIND_DOWN_READ_INTERVAL_MS);
}

// A switch keeps the run going when the new mode drives it the same way: AUTO keeps any direction, and HEAT or COOL
// continue a run of that direction. A run in AUTO of unknown direction counts as continuing.
static constexpr bool continues_run(MitsubishiCN105::Mode from, MitsubishiCN105::Mode to,
                                    MitsubishiCN105::RunDirection direction) {
  using Mode = MitsubishiCN105::Mode;
  using RunDirection = MitsubishiCN105::RunDirection;
  if (to == Mode::AUTO) {
    return direction != RunDirection::RUN_DIRECTION_NONE;
  }
  const RunDirection implied = to == Mode::HEAT   ? RunDirection::RUN_DIRECTION_HEATING
                               : to == Mode::COOL ? RunDirection::RUN_DIRECTION_COOLING
                                                  : RunDirection::RUN_DIRECTION_NONE;
  return implied != RunDirection::RUN_DIRECTION_NONE &&
         (direction == implied || (from == Mode::AUTO && direction == RunDirection::RUN_DIRECTION_NONE));
}

// The unit keeps reporting "running" while it winds down from a run that a power-off or a mode change ended.
// A change during a hold neither restarts nor ends it, since operating is already false.
bool MitsubishiCN105::hold_if_run_ended_(bool was_on, Mode was_mode) {
  if (!this->status_.operating || !was_on || this->is_operating_status_unsupported_()) {
    return false;
  }
  if (this->status_.power_on &&
      (was_mode == this->status_.mode || continues_run(was_mode, this->status_.mode, this->run_direction_))) {
    return false;
  }
  this->status_.operating = false;
  this->wind_down_reads_ = 1;
  // The first read is due right away
  this->wind_down_read_ms_ = get_loop_time_ms() - WIND_DOWN_READ_INTERVAL_MS;
  return true;
}

// Called before a local power or mode change, so a change reverted before it is sent does not start a hold.
void MitsubishiCN105::save_unsent_power_and_mode_() {
  if (!this->pending_updates_.contains(PropertyId::POWER) && !this->pending_updates_.contains(PropertyId::MODE)) {
    this->unsent_from_power_on_ = this->status_.power_on;
    this->unsent_from_mode_ = this->status_.mode;
  }
}

// AUTO keeps the direction of a run, and infers it from room vs. target temperature only when the run starts: a run
// that starts at a tie stays without a direction, as the unit may still be overshooting either way.
void MitsubishiCN105::update_run_direction_(bool was_operating) {
  if (!this->status_.power_on || !this->status_.operating) {
    this->run_direction_ = RunDirection::RUN_DIRECTION_NONE;
    return;
  }
  switch (this->status_.mode) {
    case Mode::HEAT:
      this->run_direction_ = RunDirection::RUN_DIRECTION_HEATING;
      break;
    case Mode::COOL:
      this->run_direction_ = RunDirection::RUN_DIRECTION_COOLING;
      break;
    case Mode::AUTO:
      if (this->run_direction_ != RunDirection::RUN_DIRECTION_NONE || was_operating) {
        break;
      }
      if (this->status_.room_temperature > this->status_.target_temperature) {
        this->run_direction_ = RunDirection::RUN_DIRECTION_COOLING;
      } else if (this->status_.room_temperature < this->status_.target_temperature) {
        this->run_direction_ = RunDirection::RUN_DIRECTION_HEATING;
      }
      break;
    default:
      this->run_direction_ = RunDirection::RUN_DIRECTION_NONE;
      break;
  }
}

// A mode or power change makes the operating status stale, so read it again without waiting for the interval.
// A wind-down hold has its own reads.
void MitsubishiCN105::request_telemetry_refresh_() {
  if (this->telemetry_refresh_ == TelemetryRefresh::TELEMETRY_REFRESH_NONE &&
      !this->is_operating_status_unsupported_() && this->wind_down_reads_ == 0) {
    this->telemetry_refresh_ = TelemetryRefresh::TELEMETRY_REFRESH_REQUESTED;
  }
}

uint8_t MitsubishiCN105::next_status_msg_type_() const {
  switch (this->current_status_msg_type_) {
    case STATUS_MSG_SETTINGS:
      // An early refresh only needs the operating status.
      return this->is_early_telemetry_refresh_() ? STATUS_MSG_OPERATING_STATUS : STATUS_MSG_ROOM_TEMPERATURE;
    case STATUS_MSG_ROOM_TEMPERATURE:
      return this->is_operating_status_unsupported_() ? STATUS_MSG_NONE : STATUS_MSG_OPERATING_STATUS;
    default:
      return STATUS_MSG_NONE;
  }
}

// Changes are reported once the request chain ends, so a cycle publishes once with all of its responses applied.
bool MitsubishiCN105::take_status_changed_() {
  if (this->state_ == State::DEFERRED_STATUS_REQUEST || !this->is_status_initialized()) {
    return false;
  }
  const bool changed = this->status_changed_;
  this->status_changed_ = false;
  return changed;
}

void MitsubishiCN105::send_packet_(std::span<const uint8_t> packet) {
  dump_buffer_vv("TX", packet.data(), packet.size());
  this->device_.write_array(packet.data(), packet.size());
  this->operation_start_ms_ = get_loop_time_ms();
}

void MitsubishiCN105::update_status_() {
  std::array<uint8_t, REQUEST_PAYLOAD_LEN> payload{this->current_status_msg_type_};
  this->send_packet_(make_packet(PACKET_TYPE_STATUS_REQUEST, payload));
}

bool MitsubishiCN105::process_rx_packet_(uint8_t type, const uint8_t *payload, size_t len) {
#ifdef USE_MITSUBISHI_CN105_INSTALLER_NUMBER
  if (this->state_ == State::STATE_WRITING_INSTALLER_SETTINGS) {
    if (type == PACKET_TYPE_WRITE_SETTINGS_RESPONSE && len == REQUEST_PAYLOAD_LEN) {
      if (payload[0] != 0) {
        ESP_LOGW(TAG, "Installer write response status 0x%02X; reading back without retrying write", payload[0]);
      }
      this->installer_read_received_ = true;
    }
    return false;
  }
  if (this->state_ == State::STATE_READING_INSTALLER_SETTINGS) {
    if (type == PACKET_TYPE_STATUS_RESPONSE && len == REQUEST_PAYLOAD_LEN && payload[0] == this->installer_read_code_) {
      ESP_LOGV(TAG, "Function settings response 0x%02X", payload[0]);
      auto &pages = this->installer_verify_ ? this->installer_pages_ : this->installer_expected_pages_;
      auto &page = pages[payload[0] == FUNCTION_SETTINGS_PART1 ? 0 : 1];
      std::copy_n(payload, page.size(), page.begin());
      this->installer_read_received_ = true;
    }
    return false;
  }
#endif
  switch (type) {
    case PACKET_TYPE_CONNECT_RESPONSE:
      this->set_state_(State::CONNECTED);
      return false;

    case PACKET_TYPE_STATUS_RESPONSE:
      return this->process_status_packet_(payload, len);

    case PACKET_TYPE_WRITE_SETTINGS_RESPONSE:
#ifdef USE_MITSUBISHI_CN105_INSTALLER_NUMBER
      if (this->state_ == State::APPLYING_SETTINGS && this->installer_restore_attempt_ != 0) {
        if (len != REQUEST_PAYLOAD_LEN)
          return false;
        if (payload[0] != 0) {
          ESP_LOGW(TAG, "Climate restore rejected (status 0x%02X)", payload[0]);
          this->installer_restore_failed_ = true;
          this->installer_restore_attempt_ = 0;
          this->current_status_msg_type_ = STATUS_MSG_SETTINGS;
          this->status_update_wait_credit_ms_ = 0;
          this->set_state_(State::DEFERRED_STATUS_REQUEST);
          return false;
        }
      }
      // A later acknowledged climate write can supersede a failed restoration. A remote
      // temperature ACK or a partial restore ACK does not confirm recovery.
      if (this->state_ == State::APPLYING_SETTINGS && this->installer_recovery_write_ && len == REQUEST_PAYLOAD_LEN &&
          payload[0] == 0) {
        this->installer_restore_failed_ = false;
      }
#endif
      this->set_state_(State::SETTINGS_APPLIED);
      return false;

    default:
      ESP_LOGVV(TAG, "RX unknown packet type 0x%02X", type);
      return false;
  }
}

bool MitsubishiCN105::process_status_packet_(const uint8_t *payload, size_t len) {
  if (len == 0) {
    ESP_LOGVV(TAG, "RX status packet too short");
    return false;
  }

  const auto previous = this->status_;
  const auto msg_type = payload[0];
  if (!this->parse_status_payload_(msg_type, payload + 1, len - 1)) {
    return false;
  }

#ifdef USE_MITSUBISHI_CN105_INSTALLER_NUMBER
  if (msg_type == STATUS_MSG_SETTINGS && this->state_ == State::UPDATING_STATUS && this->installer_restore_pending_) {
    this->restore_installer_status_();
  }
#endif

  const bool power_or_mode_changed = previous.power_on != this->status_.power_on || previous.mode != this->status_.mode;
  if (power_or_mode_changed) {
    this->hold_if_run_ended_(previous.power_on, previous.mode);
    this->request_telemetry_refresh_();
  }
  this->update_run_direction_(previous.operating);

  if (msg_type == this->current_status_msg_type_) {
    this->set_state_(State::STATUS_UPDATED);
  }

  bool changed = power_or_mode_changed || previous.fan_mode != this->status_.fan_mode ||
                 previous.target_temperature != this->status_.target_temperature ||
                 previous.vane_mode != this->status_.vane_mode ||
                 previous.wide_vane_mode != this->status_.wide_vane_mode;

  if (this->is_telemetry_polling_enabled()) {
    changed |=
        previous.room_temperature != this->status_.room_temperature || previous.operating != this->status_.operating;
  }

  this->status_changed_ |= changed;
  return this->take_status_changed_();
}

#ifdef USE_MITSUBISHI_CN105_INSTALLER_NUMBER
void MitsubishiCN105::restore_installer_status_() {
  // The first normal settings response after an installer transaction may report reset settings.
  // Pending climate commands are newer than the snapshot and must not be overwritten.
  // Use the snapshot once. Any resulting write is tracked separately until its reply or a reconnect.
  this->installer_restore_pending_ = false;
  this->installer_restore_failed_ = false;
  const auto &saved = this->installer_saved_status_;
  const auto restore = [this](PropertyId id, auto before, auto after, auto setter) {
    if (!this->pending_updates_.contains(id) && before != after) {
      (this->*setter)(before);
      if (this->pending_updates_.contains(id)) {
        this->installer_restore_attempt_ = 1;
        ESP_LOGI(TAG, "Restoring climate property %u after installer transaction", static_cast<unsigned>(id));
      } else {
        this->installer_restore_failed_ = true;
        ESP_LOGW(TAG, "Could not restore climate property %u after installer transaction", static_cast<unsigned>(id));
      }
    }
  };
  restore(PropertyId::POWER, saved.power_on, this->status_.power_on, &MitsubishiCN105::set_power);
  if (saved.mode != Mode::UNKNOWN) {
    restore(PropertyId::MODE, saved.mode, this->status_.mode, &MitsubishiCN105::set_mode);
  }
  if (std::isfinite(saved.target_temperature)) {
    restore(PropertyId::TEMPERATURE, saved.target_temperature, this->status_.target_temperature,
            &MitsubishiCN105::set_target_temperature);
  }
  if (saved.fan_mode != FanMode::UNKNOWN) {
    restore(PropertyId::FAN, saved.fan_mode, this->status_.fan_mode, &MitsubishiCN105::set_fan_mode);
  }
  if (saved.vane_mode != VaneMode::UNKNOWN) {
    restore(PropertyId::VANE, saved.vane_mode, this->status_.vane_mode, &MitsubishiCN105::set_vane_mode);
  }
  if (saved.wide_vane_mode != WideVaneMode::UNKNOWN) {
    restore(PropertyId::WIDE_VANE, saved.wide_vane_mode, this->status_.wide_vane_mode,
            &MitsubishiCN105::set_wide_vane_mode);
  }
}

#endif

bool MitsubishiCN105::parse_status_payload_(uint8_t msg_type, const uint8_t *payload, size_t len) {
  Property::Decoder<UpdateFlags> decoder{std::span{payload, len}, this->property_context_, this->pending_updates_};
  switch (msg_type) {
    case STATUS_MSG_SETTINGS:
      if (!decoder.decode_settings(this->status_)) {
        ESP_LOGVV(TAG, "RX settings payload too short");
        return false;
      }
      return true;

    case STATUS_MSG_ROOM_TEMPERATURE:
      if (!decoder.decode_room_temperature(this->status_)) {
        ESP_LOGVV(TAG, "RX room temperature payload too short");
        return false;
      }
      return true;

    case STATUS_MSG_OPERATING_STATUS:
      if (!decoder.decode_operating_status(this->status_)) {
        ESP_LOGVV(TAG, "RX operating status payload too short");
        return false;
      }
      this->operating_status_misses_ = 0;
      // The hold ends at the first "stopped" report, or after WIND_DOWN_HELD_READS reads
      if (this->wind_down_reads_ != 0 && this->status_.operating && this->wind_down_reads_ <= WIND_DOWN_HELD_READS) {
        ESP_LOGV(TAG, "Ignoring running report during wind-down");
        this->status_.operating = false;
        this->wind_down_reads_++;
        this->wind_down_read_ms_ = get_loop_time_ms();
      } else {
        this->wind_down_reads_ = 0;
      }
      return true;

    default:
      ESP_LOGVV(TAG, "RX unsupported status msg type 0x%02X", msg_type);
      return false;
  }
}

void MitsubishiCN105::set_remote_temperature(float temperature) {
  if (std::isnan(temperature)) {
    ESP_LOGD(TAG, "Ignoring NaN remote temperature");
    return;
  }
  if (temperature < 8.0f || temperature > 39.5f) {
    ESP_LOGD(TAG, "Ignoring out-of-range remote temperature: %.1f", temperature);
    return;
  }
  this->set_remote_temperature_half_deg_(static_cast<uint8_t>(std::round(temperature * 2.0f)));
}

void MitsubishiCN105::clear_remote_temperature() {
  this->set_remote_temperature_half_deg_(REMOTE_TEMPERATURE_DISABLED);
}

void MitsubishiCN105::set_remote_temperature_half_deg_(uint8_t temperature_half_deg) {
  this->remote_temperature_half_deg_ = temperature_half_deg;
  this->pending_updates_.set(Property::Temperature::Remote::ID);
}

void MitsubishiCN105::set_power(bool power_on) {
  this->save_unsent_power_and_mode_();
  this->status_.power_on = power_on;
  this->pending_updates_.set(Property::Power::ID);
}

void MitsubishiCN105::set_target_temperature(float target_temperature) {
  if (target_temperature < 16 || target_temperature > 31) {
    ESP_LOGD(TAG, "Setting temperature out-of-range: %.1f", target_temperature);
    return;
  }
  this->status_.target_temperature = target_temperature;
  this->pending_updates_.set(Property::Temperature::Target::ID);
}

void MitsubishiCN105::set_mode(Mode mode) {
  this->save_unsent_power_and_mode_();
  if (!Property::Mode::validate_and_set(mode, this->status_, this->pending_updates_)) {
    ESP_LOGD(TAG, "Ignoring invalid mode: %u", static_cast<uint8_t>(mode));
  }
}

void MitsubishiCN105::set_fan_mode(FanMode fan_mode) {
  if (!Property::FanMode::validate_and_set(fan_mode, this->status_, this->pending_updates_)) {
    ESP_LOGD(TAG, "Ignoring invalid fan mode: %u", static_cast<uint8_t>(fan_mode));
  }
}

void MitsubishiCN105::set_vane_mode(VaneMode vane_mode) {
  if (!Property::VaneMode::validate_and_set(vane_mode, this->status_, this->pending_updates_)) {
    ESP_LOGD(TAG, "Ignoring invalid vane mode: %u", static_cast<uint8_t>(vane_mode));
  }
}

void MitsubishiCN105::set_wide_vane_mode(WideVaneMode wide_vane_mode) {
  if (!Property::WideVaneMode::validate_and_set(wide_vane_mode, this->status_, this->pending_updates_)) {
    ESP_LOGD(TAG, "Ignoring invalid wide vane mode: %u", static_cast<uint8_t>(wide_vane_mode));
  }
}

void MitsubishiCN105::apply_settings_() {
  std::array<uint8_t, REQUEST_PAYLOAD_LEN> payload{};
#ifdef USE_MITSUBISHI_CN105_INSTALLER_NUMBER
  // Start a retry with the properties already sent. The encoder overlays newer local settings.
  if (this->installer_restore_attempt_ > 1)
    payload = this->installer_restore_payload_;
#endif
  Property::Encoder<UpdateFlags> encoder{payload.data(), this->property_context_, this->pending_updates_};
  if (this->pending_updates_.contains(PropertyId::POWER) || this->pending_updates_.contains(PropertyId::MODE)) {
    this->status_changed_ |= this->hold_if_run_ended_(this->unsent_from_power_on_, this->unsent_from_mode_);
    this->request_telemetry_refresh_();
  }
  // Local changes reach the hold and the run direction only once they are sent; they never start a run
  this->update_run_direction_(this->status_.operating);

  // Apply all other pending settings first; handle REMOTE_TEMPERATURE last
  const bool remote_only = payload[0] == 0 && this->pending_updates_.contains_only(Property::Temperature::Remote::ID);
#ifdef USE_MITSUBISHI_CN105_INSTALLER_NUMBER
  this->installer_recovery_write_ =
      this->installer_restore_failed_ && this->installer_restore_attempt_ == 0 && !remote_only;
#endif
  if (remote_only) {
    encoder.encode_remote_temperature(this->remote_temperature_half_deg_);
  } else {
    encoder.encode_settings(this->status_);
#ifdef USE_MITSUBISHI_CN105_INSTALLER_NUMBER
    if (this->installer_restore_attempt_ != 0)
      this->installer_restore_payload_ = payload;
#endif
  }

  this->send_packet_(make_packet(PACKET_TYPE_WRITE_SETTINGS_REQUEST, payload));
}

// Indexed by State
PROGMEM_STRING_TABLE(StateStrings, "Not connected", "Connecting", "Connected", "UpdatingStatus", "StatusUpdated",
                     "DeferredStatusRequest", "ScheduleNextStatusUpdate", "WaitingForScheduledStatusUpdate",
                     "ApplyingSettings", "SettingsApplied", "ReadTimeout",
#ifdef USE_MITSUBISHI_CN105_INSTALLER_NUMBER
                     "ReadingInstallerSettings", "WritingInstallerSettings",
#endif
                     "Unknown");

const LogString *MitsubishiCN105::state_to_string(State state) { return StateStrings::get_log_str(state); }

}  // namespace esphome::mitsubishi_cn105
