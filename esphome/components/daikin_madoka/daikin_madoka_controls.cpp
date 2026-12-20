#include "daikin_madoka.h"

#include <cstring>
#if defined(USE_ESP32) && defined(USE_DAIKIN_MADOKA_EXTENDED)

#include "esphome/core/application.h"
#include "esphome/core/log.h"
#ifdef USE_OTA
#include "esphome/components/ota/ota_backend.h"
#endif

namespace esphome::daikin_madoka {
using namespace esphome::climate;
ESPHOME_LOG_TAG(TAG, "daikin_madoka");

static constexpr uint32_t LAYOUT_PREFERENCE = 0x4D444B01U;
static constexpr uint8_t SINGLE = 1, DUAL = 2;

void DaikinMadoka::setup() {
  // The native API enumerates entities and climate features at connection.
  // Only decide visibility at boot, before the API can see these entities.
  if (this->auto_target_number_ && this->heat_target_number_ && this->cool_target_number_) {
    uint8_t saved = 0;
    this->layout_pref_ = this->make_entity_preference<uint8_t>(LAYOUT_PREFERENCE, true);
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
  if (this->controller_connected_binary_sensor_) {
    this->controller_connected_binary_sensor_->publish_initial_state(false);
  }
  publish_text(this->command_status_text_sensor_, "Idle");
}

bool DaikinMadoka::layout_matches_() const {
  if (this->setpoints_.profile == TargetProfile::TARGET_PROFILE_UNKNOWN) {
    return false;
  }
  return !this->auto_target_number_ ||
         this->single_target_ == (this->setpoints_.profile != TargetProfile::TARGET_PROFILE_INDEPENDENT);
}

void DaikinMadoka::observe_layout_() {
  if (!this->auto_target_number_) {
    return;
  }
  if (this->setpoints_.profile == TargetProfile::TARGET_PROFILE_UNKNOWN || this->layout_matches_()) {
    if (this->layout_confirmations_ != 0) {
      this->layout_confirmations_ = 0;
      this->cancel_timeout(LAYOUT_TIMEOUT_ID);
    }
    return;
  }
  // Do not change discovery on a transient reply, a lost link or a gap-only change.
  if (this->layout_confirmations_ >= 3) {
    return;
  }
  if (++this->layout_confirmations_ < 3) {
    return;
  }
  this->set_timeout(LAYOUT_TIMEOUT_ID, 2000, [this]() {
    this->layout_confirmations_ = 0;
    if (!App.is_setup_complete() || !this->link_active_ || this->node_state != espbt::ClientState::ESTABLISHED ||
        this->command_type_ || this->reading_diagnostics_ || this->reset_pending_ ||
        this->setpoints_.profile == TargetProfile::TARGET_PROFILE_UNKNOWN || this->layout_matches_()) {
      return;
    }
#ifdef USE_OTA
    ota::UpdateLock guard;
    if (!guard.try_acquire())
      return;
#endif
    const uint8_t desired = this->setpoints_.profile == TargetProfile::TARGET_PROFILE_INDEPENDENT ? DUAL : SINGLE;
    uint8_t check = 0;
    if (!this->layout_pref_.save(&desired) || !global_preferences->sync() || !this->layout_pref_.load(&check) ||
        check != desired) {
      ESP_LOGW(TAG, "Cannot persist the target layout, postponing restart");
      return;
    }
    ESP_LOGI(TAG, "Target layout changed, restarting to refresh discovery");
    App.safe_reboot();
  });
}

void DaikinMadoka::sync_targets_() {
  const auto *label = this->setpoints_.description();
  publish_text(this->temperature_profile_text_sensor_, label);
  const auto sync = [ready = this->layout_matches_()](number::Number *control, float value) {
    if (!control || control->is_internal()) {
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
  if (this->single_target_) {
    sync(this->auto_target_number_, this->target_temperature);
  } else {
    sync(this->heat_target_number_, this->heat_);
    sync(this->cool_target_number_, this->cool_);
  }
}

void DaikinMadoka::set_target(uint8_t tag, float value) {
  if (!this->link_active_ || this->node_state != espbt::ClientState::ESTABLISHED) {
    return;
  }
  if (this->single_target_ && tag == 0) {
    tag = this->mode == CLIMATE_MODE_HEAT ? 0x21 : 0x20;
  } else if (this->single_target_ || (tag != 0x20 && tag != 0x21)) {
    return;
  }
  if (!this->layout_matches_()) {
    this->reject_temperature_();
    return;
  }
  const auto requested = std::optional<float>(value);
  const auto args = this->setpoints_.encode(tag == 0x21 ? requested : std::nullopt,
                                            tag == 0x20 ? requested : std::nullopt, this->heat_, this->cool_);
  if (args.empty()) {
    this->reject_temperature_();
    return;
  }
  this->enqueue_query_(CMD_SET_SETPOINT, args, true);
  this->update();
}

void DaikinMadoka::set_display_level(uint8_t tag, float value) {
  if (this->node_state != espbt::ClientState::ESTABLISHED || tag < 0x31 || tag > 0x33 || !std::isfinite(value) ||
      value < 0 || value > 19 || std::floor(value) != value) {
    return;
  }
  this->enqueue_query_(CMD_SET_DISPLAY, std::array<uint8_t, 3>{tag, 1, static_cast<uint8_t>(value)});
  if (!this->query_cooldown_) {
    this->send_next_query_();
  }
}

void DaikinMadoka::set_fan_channel(uint8_t tag, size_t index) {
  static constexpr std::array<uint8_t, 4> SPEEDS{0, 1, 3, 5};
  if (this->node_state != espbt::ClientState::ESTABLISHED || (tag != 0x20 && tag != 0x21) || index >= SPEEDS.size()) {
    return;
  }
  // Both Home Assistant selectors use the same paired write as the climate control.
  const uint8_t speed = SPEEDS[index];
  this->enqueue_query_(CMD_SET_FAN_SPEED, std::array<uint8_t, 6>{0x20, 1, speed, 0x21, 1, speed});
  this->update();
}

// Only an explicit button press reaches this path. A reset is never retried or restored on boot.
void DaikinMadoka::reset_filter() {
  if (this->node_state != espbt::ClientState::ESTABLISHED || this->reset_pending_ || this->reset_lock_) {
    return;
  }
  this->reset_pending_ = true;
  this->set_timeout(RESET_ARM_ID, 2500, [this]() { this->reset_pending_ = false; });
  this->enqueue_query_(CMD_RESET_FILTER, std::array<uint8_t, 6>{0x51, 1, 1, 0xFE, 1, 1});
  if (!this->query_cooldown_) {
    this->send_next_query_();
  }
}

void DaikinMadoka::on_control_sent_(uint16_t cmd) {
  if (cmd == CMD_SET_DISPLAY) {
    this->set_timeout(DISPLAY_READ_ID, 600, [this]() { this->schedule_read_(0x0302, 1); });
  } else if (cmd == CMD_RESET_FILTER) {
    ++this->reset_submissions_;
    this->reset_lock_ = true;
    this->set_timeout(RESET_LOCK_ID, 30000, [this]() { this->reset_lock_ = false; });
    this->set_timeout(FILTER_READ_ID, 1200, [this]() { this->schedule_read_(0x0100, 1); });
  }
}

void DaikinMadoka::sync_controls_(uint16_t cmd) {
  if (cmd == CMD_GET_SETPOINT) {
    this->sync_targets_();
    return;
  }
  // Always mirror confirmed reads. Never publish a requested value from the write path.
  if (cmd == 0x0302) {
    const auto sync = [](number::Number *control, sensor::Sensor *sensor) {
      if (!control) {
        return;
      }
      if (sensor && sensor->has_state()) {
        const float value = sensor->get_state();
        if (!control->has_state() || control->state != value) {
          control->publish_state(value);
        }
      } else if (control->has_state()) {
        control->publish_state(NAN);
        control->set_has_state(false);
      }
    };
    sync(this->screen_contrast_number_, this->display_contrast_sensor_);
    sync(this->screen_brightness_number_, this->display_brightness_sensor_);
    sync(this->led_ring_number_, this->ring_brightness_sensor_);
  } else if (cmd == CMD_GET_FAN_SPEED) {
    const auto sync = [](select::Select *control, text_sensor::TextSensor *sensor) {
      if (!control) {
        return;
      }
      if (sensor && sensor->has_state()) {
        const auto index = control->index_of(sensor->get_state());
        if (index && (!control->has_state() || control->active_index().value() != *index)) {
          control->publish_state(*index);
        }
      } else if (control->has_state()) {
        // Queue the native-API update, including the missing-state bit.
        const auto last = control->active_index();
        if (last) {
          control->publish_state(*last);
        }
        control->set_has_state(false);
      }
    };
    sync(this->heating_speed_select_, this->heating_fan_text_sensor_);
    sync(this->cooling_speed_select_, this->cooling_fan_text_sensor_);
  }
}

void DaikinMadoka::publish_command_(const char *state) {
  char status[48];
  std::snprintf(status, sizeof(status), "%s (%s)", state, this->command_type_);
  publish_text(this->command_status_text_sensor_, status);
}

void DaikinMadoka::track_command_(uint16_t cmd, std::span<const uint8_t> args) {
  if (!this->command_status_text_sensor_ && !this->auto_target_number_) {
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
  if (this->node_state != espbt::ClientState::ESTABLISHED || this->verification_round_ >= 2) {
    this->clear_commands_();
    return;
  }
  // The ordinary post-write read is first. Only retry outstanding reads, never the setting.
  ++this->verification_round_;
  this->set_timeout(COMMAND_READ_ID, 3000, [this]() { this->verify_commands_(); });
  if (this->reading_diagnostics_) {
    return;
  }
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

}  // namespace esphome::daikin_madoka
#endif
