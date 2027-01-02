#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "tuya_fan.h"

namespace esphome::tuya {

ESPHOME_LOG_TAG(TAG, "tuya.fan");

void TuyaFan::setup() {
  auto speed_id = this->speed_id_;
  if (speed_id.has_value()) {
    this->parent_->register_listener(*speed_id, this->optimistic_, [this](const TuyaDatapoint &datapoint) {
      // Record the type first: publish_state() runs automations which may
      // write the speed back, and that write uses speed_type_
      this->speed_type_ = datapoint.type;
      if (datapoint.type == TuyaDatapointType::ENUM) {
        ESP_LOGV(TAG, "MCU reported speed of: %d", datapoint.value_enum);
        if (datapoint.value_enum >= this->speed_count_) {
          ESP_LOGE(TAG, "Speed has invalid value %d", datapoint.value_enum);
        } else {
          this->speed = datapoint.value_enum + 1;
          this->publish_state();
        }
      } else if (datapoint.type == TuyaDatapointType::INTEGER) {
        ESP_LOGV(TAG, "MCU reported speed of: %d", datapoint.value_int);
        this->speed = datapoint.value_int;
        this->publish_state();
      } else if (datapoint.type == TuyaDatapointType::STRING) {
        // parse_number() stops at an embedded NUL, so "2\0junk" would
        // otherwise be accepted as 2
        bool has_nul = datapoint.value_string.find('\0') != std::string::npos;
        auto speed = parse_number<int>(datapoint.value_string);
        if (has_nul || !speed.has_value() || *speed < 0 || *speed > this->speed_count_) {
          ESP_LOGE(TAG, "Speed has invalid value '%s'", datapoint.value_string.c_str());
        } else {
          ESP_LOGV(TAG, "MCU reported speed of: %d", *speed);
          this->speed = *speed;
          this->publish_state();
        }
      }
    });
  }
  auto switch_id = this->switch_id_;
  if (switch_id.has_value()) {
    this->parent_->register_listener(*switch_id, this->optimistic_, [this](const TuyaDatapoint &datapoint) {
      ESP_LOGV(TAG, "MCU reported switch is: %s", ONOFF(datapoint.value_bool));
      this->state = datapoint.value_bool;
      this->publish_state();
    });
  }
  auto oscillation_id = this->oscillation_id_;
  if (oscillation_id.has_value()) {
    this->parent_->register_listener(*oscillation_id, this->optimistic_, [this](const TuyaDatapoint &datapoint) {
      // Whether data type is BOOL or ENUM, it will still be a 1 or a 0, so the functions below are valid in both
      // scenarios
      ESP_LOGV(TAG, "MCU reported oscillation is: %s", ONOFF(datapoint.value_bool));
      this->oscillating = datapoint.value_bool;
      this->publish_state();

      this->oscillation_type_ = datapoint.type;
    });
  }
  auto direction_id = this->direction_id_;
  if (direction_id.has_value()) {
    this->parent_->register_listener(*direction_id, this->optimistic_, [this](const TuyaDatapoint &datapoint) {
      ESP_LOGD(TAG, "MCU reported reverse direction is: %s", ONOFF(datapoint.value_bool));
      this->direction = datapoint.value_bool ? fan::FanDirection::REVERSE : fan::FanDirection::FORWARD;
      this->publish_state();
    });
  }

  this->parent_->add_on_initialized_callback([this]() {
    auto restored = this->restore_state_();
    if (restored)
      restored->to_call(*this).perform();
  });
}

void TuyaFan::dump_config() {
  LOG_FAN("", "Tuya Fan", this);
  auto speed_dp_id = this->speed_id_;
  if (speed_dp_id.has_value()) {
    ESP_LOGCONFIG(TAG, "  Speed has datapoint ID %u", *speed_dp_id);
  }
  auto switch_dp_id = this->switch_id_;
  if (switch_dp_id.has_value()) {
    ESP_LOGCONFIG(TAG, "  Switch has datapoint ID %u", *switch_dp_id);
  }
  auto oscillation_dp_id = this->oscillation_id_;
  if (oscillation_dp_id.has_value()) {
    ESP_LOGCONFIG(TAG, "  Oscillation has datapoint ID %u", *oscillation_dp_id);
  }
  auto direction_dp_id = this->direction_id_;
  if (direction_dp_id.has_value()) {
    ESP_LOGCONFIG(TAG, "  Direction has datapoint ID %u", *direction_dp_id);
  }
}

fan::FanTraits TuyaFan::get_traits() {
  return fan::FanTraits(this->oscillation_id_.has_value(), this->speed_id_.has_value(), this->direction_id_.has_value(),
                        this->speed_count_);
}

// The parent skips a value equal to the last MCU report, which an MCU that does not report back leaves stale, so
// optimistic mode always sends
void TuyaFan::set_boolean_(uint8_t datapoint_id, bool value) {
  if (this->optimistic_) {
    this->parent_->force_set_boolean_datapoint_value(datapoint_id, value);
  } else {
    this->parent_->set_boolean_datapoint_value(datapoint_id, value);
  }
}

void TuyaFan::set_enum_(uint8_t datapoint_id, uint8_t value) {
  if (this->optimistic_) {
    this->parent_->force_set_enum_datapoint_value(datapoint_id, value);
  } else {
    this->parent_->set_enum_datapoint_value(datapoint_id, value);
  }
}

void TuyaFan::set_integer_(uint8_t datapoint_id, uint32_t value) {
  if (this->optimistic_) {
    this->parent_->force_set_integer_datapoint_value(datapoint_id, value);
  } else {
    this->parent_->set_integer_datapoint_value(datapoint_id, value);
  }
}

void TuyaFan::set_string_(uint8_t datapoint_id, const char *value) {
  if (this->optimistic_) {
    this->parent_->force_set_string_datapoint_value(datapoint_id, value);
  } else {
    this->parent_->set_string_datapoint_value(datapoint_id, value);
  }
}

void TuyaFan::control(const fan::FanCall &call) {
  const auto requested_state = call.get_state();
  // Optimistic mode: a call that turns the fan off writes the switch datapoint alone. The boot restore performs OFF
  // together with the saved speed and direction, and an MCU may start the fan when it receives a speed. What the
  // call carried is held back and sent with the next call that turns the fan on
  const bool hold_back =
      this->optimistic_ && this->switch_id_.has_value() && requested_state.has_value() && !*requested_state;
  const bool turning_on = requested_state.has_value() && *requested_state;

  auto send_oscillating = call.get_oscillating();
  auto send_direction = call.get_direction();
  auto send_speed = call.get_speed();
  if (hold_back) {
    if (send_oscillating.has_value())
      this->held_oscillating_ = send_oscillating;
    if (send_direction.has_value())
      this->held_direction_ = send_direction;
    if (send_speed.has_value())
      this->held_speed_ = send_speed;
    send_oscillating.reset();
    send_direction.reset();
    send_speed.reset();
  } else {
    if (turning_on) {
      if (!send_oscillating.has_value() && this->held_oscillating_.has_value()) {
        send_oscillating = this->held_oscillating_;
        this->oscillating = *send_oscillating;
      }
      if (!send_direction.has_value() && this->held_direction_.has_value()) {
        send_direction = this->held_direction_;
        this->direction = *send_direction;
      }
      if (!send_speed.has_value() && this->held_speed_.has_value()) {
        send_speed = this->held_speed_;
        this->speed = *send_speed;
      }
    }
    // a value that is sent now replaces the held one
    if (send_oscillating.has_value())
      this->held_oscillating_.reset();
    if (send_direction.has_value())
      this->held_direction_.reset();
    if (send_speed.has_value())
      this->held_speed_.reset();
  }

  auto switch_id = this->switch_id_;
  if (switch_id.has_value() && requested_state.has_value())
    this->set_boolean_(*switch_id, *requested_state);
  auto osc_id = this->oscillation_id_;
  if (osc_id.has_value() && send_oscillating.has_value()) {
    if (this->oscillation_type_ == TuyaDatapointType::ENUM) {
      this->set_enum_(*osc_id, *send_oscillating);
    } else if (this->oscillation_type_ == TuyaDatapointType::BOOLEAN || this->optimistic_) {
      // Until the MCU reports the type, optimistic mode assumes a boolean datapoint
      this->set_boolean_(*osc_id, *send_oscillating);
    }
  }
  auto dir_id = this->direction_id_;
  if (dir_id.has_value() && send_direction.has_value()) {
    bool enable = *send_direction == fan::FanDirection::REVERSE;
    this->set_enum_(*dir_id, enable);
  }
  auto spd_id = this->speed_id_;
  if (spd_id.has_value() && send_speed.has_value()) {
    if (this->speed_type_ == TuyaDatapointType::ENUM) {
      this->set_enum_(*spd_id, *send_speed - 1);
    } else if (this->speed_type_ == TuyaDatapointType::STRING) {
      char buf[UINT32_MAX_STR_SIZE];
      uint32_to_str(buf, *send_speed);
      this->set_string_(*spd_id, buf);
    } else if (this->speed_type_ == TuyaDatapointType::INTEGER || this->optimistic_) {
      // Until the MCU reports the type, optimistic mode assumes an integer datapoint
      this->set_integer_(*spd_id, *send_speed);
    }
  }

  if (!this->optimistic_)
    return;
  // the optimistic block stays exactly as it is
  // FanCall::validate_() already dropped the fields this fan's traits do not support; the on/off state is kept
  // even without a switch datapoint, so a speed-only fan still reports turning on
  auto state = call.get_state();
  if (state.has_value())
    this->state = *state;
  auto oscillating = call.get_oscillating();
  if (oscillating.has_value())
    this->oscillating = *oscillating;
  auto direction = call.get_direction();
  if (direction.has_value())
    this->direction = *direction;
  auto speed = call.get_speed();
  if (speed.has_value())
    this->speed = *speed;
  this->publish_state();
}

}  // namespace esphome::tuya
