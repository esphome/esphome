#include "daikin_madoka.h"

#if defined(USE_ESP32) && defined(USE_DAIKIN_MADOKA_EXTENDED)

#include <algorithm>

namespace esphome::daikin_madoka {

// Unit zero provides the three indoor counters independently. A reply can
// contain just the unit index. Only a complete field refreshes its own timer.
namespace {
constexpr uint32_t HOURS_READ = 0x30000;
constexpr uint32_t HOURS_EXPIRE = 0x30100;
constexpr uint32_t HOURS_RECHECK = 0x30200;
}  // namespace

sensor::Sensor *DaikinMadoka::hour_sensor_(uint8_t index) {
  switch (index) {
    case 0:
      return this->indoor_hours_sensor_;
    case 1:
      return this->fan_hours_sensor_;
    case 2:
      return this->power_hours_sensor_;
    default:
      return nullptr;
  }
}

void DaikinMadoka::schedule_hour_(uint8_t index, uint32_t delay_ms, uint8_t attempt) {
  if (!this->hour_sensor_(index)) {
    return;
  }
  this->set_timeout(HOURS_READ + index, delay_ms, [this, index, attempt]() {
    if (this->node_state != espbt::ClientState::ESTABLISHED) {
      return;
    }
    if (this->reading_diagnostics_ || this->query_cooldown_ || this->poll_pending_ || !this->query_queue_.empty()) {
      this->schedule_hour_(index, 1150, attempt);
      return;
    }
    // A valid reply replaces the fallback with the normal hourly refresh.
    if (attempt < 2) {
      this->schedule_hour_(index, 8300, attempt + 1);
    } else {
      this->schedule_hour_(index, 300000, 0);
    }
    // First request an explicit value on unit zero. On an empty reply try
    // a zero-length selector and then the whole unit. All three are GETs.
    const uint8_t tag = 0x40 + index;
    if (attempt == 0) {
      // A missing value may be temporary. Make one identical GET while idle.
      // A completed counter cancels just its own outstanding recheck.
      this->set_timeout(HOURS_RECHECK + index, 1500, [this, tag]() {
        if (this->node_state != espbt::ClientState::ESTABLISHED || this->reading_diagnostics_ ||
            this->query_cooldown_ || this->poll_pending_ || !this->query_queue_.empty()) {
          return;
        }
        this->enqueue_query_(0x0112, std::array<uint8_t, 6>{2, 1, 0, tag, 1, 0});
        this->send_next_query_();
      });
      this->enqueue_query_(0x0112, std::array<uint8_t, 6>{2, 1, 0, tag, 1, 0});
    } else if (attempt == 1) {
      this->enqueue_query_(0x0112, std::array<uint8_t, 5>{2, 1, 0, tag, 0});
    } else {
      this->enqueue_query_(0x0112, std::array<uint8_t, 3>{2, 1, 0});
    }
    this->send_next_query_();
  });
}

void DaikinMadoka::receive_hours_(std::span<const uint8_t> msg) {
  const auto unit = find_arg(msg, 2);
  if (unit.size() != 1 || unit[0] != 0) {
    return;
  }
  for (uint8_t index = 0; index < 3; ++index) {
    const auto v = find_arg(msg, 0x40 + index);
    auto *s = this->hour_sensor_(index);
    if (!s || v.size() != 4) {
      continue;
    }
    const uint32_t hours = uint32_t(v[0]) | (uint32_t(v[1]) << 8) | (uint32_t(v[2]) << 16) | (uint32_t(v[3]) << 24);
    if (hours > 0xFFFFFF) {
      continue;
    }
    this->cancel_timeout(HOURS_RECHECK + index);
    publish_number(s, static_cast<float>(hours));
    this->schedule_hour_(index, 3600000, 0);
    this->set_timeout(HOURS_EXPIRE + index, 10800000,
                      [this, index]() { publish_number(this->hour_sensor_(index), NAN); });
  }
}

void DaikinMadoka::stop_hours_() {
  for (uint8_t index = 0; index < 3; ++index) {
    this->cancel_timeout(HOURS_READ + index);
    this->cancel_timeout(HOURS_RECHECK + index);
    this->cancel_timeout(HOURS_EXPIRE + index);
    publish_number(this->hour_sensor_(index), NAN);
  }
}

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
constexpr uint32_t CLIMATE_RETRY_MS = 24000;
constexpr uint32_t READ_TIMER = 0x10000;
constexpr uint32_t EXPIRY_TIMER = 0x20000;
}  // namespace

void DaikinMadoka::start_readings_() {
  if (!this->readings_enabled_) {
    return;
  }
  for (uint8_t i = 0; i < 3; ++i) {
    this->schedule_hour_(i, 6700 + i * 2300, 0);
  }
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
  this->set_profile_({});
  for (const auto &group : READING_GROUPS) {
    this->cancel_timeout(READ_TIMER + group.cmd);
    this->cancel_timeout(EXPIRY_TIMER + group.cmd);
  }
  this->stop_hours_();
  this->clear_readings();
  this->sync_controls_(CMD_GET_SETPOINT);
  this->sync_controls_(0x0302);
  this->sync_controls_(CMD_GET_FAN_SPEED);
}

void DaikinMadoka::schedule_read_(uint16_t cmd, uint32_t delay_ms) {
  this->set_timeout(READ_TIMER + cmd, delay_ms, [this, cmd]() {
    if (this->node_state != espbt::ClientState::ESTABLISHED) {
      this->check_link_();
      return;
    }
    // Leave climate traffic and manual diagnostic reads in front of background reads.
    if (this->reading_diagnostics_ || this->query_cooldown_ || this->poll_pending_ || !this->query_queue_.empty()) {
      this->schedule_read_(cmd, 1000);
      return;
    }
    // A reply replaces this retry with the normal, slower refresh.
    this->schedule_read_(cmd, 15000);
    this->enqueue_query_(cmd, NO_ARGS);
    this->send_next_query_();
  });
}

void DaikinMadoka::receive_readings_(std::span<const uint8_t> msg) {
  if (this->node_state != espbt::ClientState::ESTABLISHED || !is_valid_message(msg)) {
    return;
  }
  const auto cmd = message_function_id(msg);
  if (!this->readings_enabled_ && (cmd != CMD_GET_SETPOINT || !this->adaptive_setpoints_)) {
    return;
  }
  if (cmd == 0x0112) {
    this->receive_hours_(msg);
    return;
  }
  // A model query can return an empty maintenance frame. A ring-only reply is not a full refresh.
  if (cmd == 0x0130 && find_arg(msg, 0x45).empty() && find_arg(msg, 0x46).empty()) {
    return;
  }
  if (cmd == 0x0302 && find_arg(msg, 0x31).empty() && find_arg(msg, 0x32).empty()) {
    return;
  }
  for (const auto &group : READING_GROUPS) {
    if (group.cmd != cmd || (group.refresh_ms != 0 && !this->has_background_reading(cmd))) {
      continue;
    }
    if (cmd == CMD_GET_SETPOINT && this->adaptive_setpoints_ &&
        (!std::isfinite(this->heat_) || !std::isfinite(this->cool_))) {
      this->clear_group(cmd);
    } else {
      this->parse_readings(msg);
    }
    this->sync_controls_(cmd);
    // Every fresh reply postpones the fallback. Healthy 10 s polls need no extra reads.
    const bool climate_group = group.refresh_ms == 0;
    this->schedule_read_(cmd, climate_group ? CLIMATE_RETRY_MS : group.refresh_ms);
    this->set_timeout(EXPIRY_TIMER + cmd, group.expiry_ms, [this, cmd, climate_group]() {
      if (climate_group) {
        this->cancel_timeout(READ_TIMER + cmd);
      }
      if (cmd == CMD_GET_SETPOINT) {
        this->set_profile_({});
      }
      this->clear_group(cmd);
      this->sync_controls_(cmd);
      if (climate_group) {
        this->expire_climate_(cmd);
      }
    });
    return;
  }
}

void DaikinMadoka::expire_climate_(uint16_t cmd) {
  switch (cmd) {
    case CMD_GET_SETTING_STATUS:
      this->power_known_ = false;
      this->power_on_ = false;
      return;
    case CMD_GET_OPERATION_MODE:
      this->device_mode_ = 0xFF;
      this->fan_mode.reset();
      break;
    case CMD_GET_SETPOINT:
      this->heat_ = this->cool_ = NAN;
      this->refresh_climate_targets_();
      break;
    case CMD_GET_FAN_SPEED:
      this->fan_mode.reset();
      break;
    case CMD_GET_SENSOR_INFORMATION:
      this->current_temperature = NAN;
      break;
    default:
      return;
  }
  this->publish_state();
}

}  // namespace esphome::daikin_madoka
#endif
