#include "homematicip_climate.h"

#include <cmath>
#include <utility>

#include "esphome/core/log.h"

namespace esphome::homematicip {

ESPHOME_LOG_TAG(TAG, "homematicip.climate");

// Each command is for a channel and goes on with parameters and their values
static constexpr uint8_t COMMAND_SET_TARGET = 0x80;
static constexpr uint8_t PARAMETER_TARGET = 2;
static constexpr uint8_t PARAMETER_MODE = 4;
static constexpr uint8_t COMMAND_SET_COOLING = 0x84;
static constexpr uint8_t PARAMETER_COOLING = 0;
static constexpr uint8_t COOLING_OFF = 0x80;
static constexpr uint8_t COOLING_ON = 0xC0;

static constexpr uint8_t VALUE_TYPE_CLIMATE = 1;  // Temperature in 0.1 degrees, humidity in percent
static constexpr uint8_t VALUE_TYPE_TARGET = 4;
static constexpr uint8_t VALUE_TYPE_ACTIVE = 13;
static constexpr uint8_t CHANNEL_COOLING = 1;
static constexpr uint8_t CHANNEL_OUTPUT = 8;

static constexpr uint8_t TARGET_MASK = 0x3F;
// The other bits of the target. If none is set, the thermostat follows its own program, as after a power failure.
static constexpr uint8_t MODE_MASK = 0xC0;
static constexpr uint8_t MODE_MANUAL = 0x40;
static constexpr uint8_t MODE_OFF = 0xC0;

static constexpr float MIN_TARGET = 5;
static constexpr float MAX_TARGET = 30;
static constexpr uint8_t DEFAULT_TARGET = 40;

void HomematicIPClimate::setup() {
  this->preference_ = this->make_entity_preference<Stored>(0, true);
  this->stored_ = {NO_SETTING, 0};
  if (Stored stored; this->preference_.load(&stored)) {
    this->stored_ = stored;
    this->old_target_ = stored.old_target;
    if (stored.setting.target != 0) {
      this->reported_ = stored.setting;
      this->is_cooling_ = stored.setting.mode == climate::CLIMATE_MODE_COOL;
    }
  }
  if (!this->setting_.has_value())  // An automation can set it before this
    this->setting_ = this->reported_;
  this->save_();
}

void HomematicIPClimate::dump_config() { LOG_CLIMATE("", "Homematic IP thermostat", this); }

climate::ClimateTraits HomematicIPClimate::traits() {
  climate::ClimateTraits traits;
  traits.add_feature_flags(climate::CLIMATE_SUPPORTS_CURRENT_TEMPERATURE | climate::CLIMATE_SUPPORTS_CURRENT_HUMIDITY |
                           climate::CLIMATE_SUPPORTS_ACTION);
  traits.set_supported_modes({climate::CLIMATE_MODE_OFF, climate::CLIMATE_MODE_HEAT, climate::CLIMATE_MODE_COOL});
  traits.set_visual_min_temperature(MIN_TARGET);
  traits.set_visual_max_temperature(MAX_TARGET);
  traits.set_visual_target_temperature_step(0.5f);
  traits.set_visual_current_temperature_step(0.1f);
  return traits;
}

void HomematicIPClimate::control(const climate::ClimateCall &call) {
  const auto target = call.get_target_temperature();
  const auto mode = call.get_mode();
  if (!target.has_value() && !mode.has_value())
    return;  // It was not valid
  // Published when the thermostat confirms it
  Setting setting{DEFAULT_TARGET, climate::CLIMATE_MODE_HEAT};
  if (this->setting_.has_value()) {
    setting = *this->setting_;
  } else if (!std::isnan(this->target_temperature)) {  // From its own program
    setting = {static_cast<uint8_t>(lroundf(this->target_temperature * 2)), this->mode};
  }
  if (target.has_value())
    setting.target = lroundf(clamp(*target, MIN_TARGET, MAX_TARGET) * 2);
  setting.mode = mode.value_or(setting.mode);
  this->setting_ = setting;
  this->send_setting_(setting);
  this->save_();
}

void HomematicIPClimate::save_() {
  const Stored stored{this->setting_.value_or(NO_SETTING), this->old_target_};
  if (stored == this->stored_)
    return;
  this->stored_ = stored;
  this->preference_.save(&stored);
  this->preference_.sync();  // The old one would be sent after a power failure
}

void HomematicIPClimate::send_setting_(const Setting &setting) {
  const uint8_t channel = this->device_->state_channel();
  const bool is_cooling = setting.mode == climate::CLIMATE_MODE_COOL;
  if (setting.mode == climate::CLIMATE_MODE_OFF) {
    this->device_->send_command({COMMAND_SET_TARGET, channel, PARAMETER_MODE, MODE_OFF});
  } else if (this->is_cooling_ != is_cooling) {
    // The target follows when this is confirmed
    if (this->old_target_ == 0 && !std::isnan(this->target_temperature))
      this->old_target_ = lroundf(this->target_temperature * 2);
    this->device_->send_command(
        {COMMAND_SET_COOLING, channel, PARAMETER_COOLING, is_cooling ? COOLING_ON : COOLING_OFF});
  } else {
    this->device_->send_command(
        {COMMAND_SET_TARGET, channel, PARAMETER_TARGET, setting.target, PARAMETER_MODE, MODE_MANUAL});
  }
}

bool HomematicIPClimate::on_status(const Status &status) {
  const uint8_t channel = this->device_->state_channel();
  const auto measured = status.find(VALUE_TYPE_CLIMATE, channel);
  const auto target = status.find(VALUE_TYPE_TARGET, channel);
  const auto cooling = status.find(VALUE_TYPE_ACTIVE, CHANNEL_COOLING);
  const auto output = status.find(VALUE_TYPE_ACTIVE, CHANNEL_OUTPUT);
  const bool is_open = !status.command.empty();
  if (measured.empty() || target.empty()) {
    const bool is_lost = is_open && status.message.empty();
    if (is_lost && !this->is_half_sent_) {
      // Otherwise the lost one would be sent some time later
      this->setting_ = this->reported_;
      this->save_();
    }
    return is_open && !is_lost;  // This says nothing about the command
  }

  const bool is_cooling = cooling.empty() ? this->is_cooling_ : cooling[0] != 0;
  const bool cooling_changed = std::exchange(this->is_cooling_, is_cooling) != is_cooling;
  const uint8_t mode = target[0] & MODE_MASK;
  const bool follows_program = mode != MODE_OFF && mode != MODE_MANUAL;
  Setting reported{static_cast<uint8_t>(target[0] & TARGET_MASK),
                   is_cooling ? climate::CLIMATE_MODE_COOL : climate::CLIMATE_MODE_HEAT};
  if (mode == MODE_OFF)  // It has no target then
    reported = {this->setting_.has_value() ? this->setting_->target : DEFAULT_TARGET, climate::CLIMATE_MODE_OFF};
  // Only the mode of a setting arrived, which nobody wants on its own
  const bool is_half = mode == MODE_MANUAL && reported.target == this->old_target_ && reported != this->setting_;
  if (!follows_program && !is_half)
    this->reported_ = reported;

  bool is_ignored = false;
  if (!follows_program && (reported == this->setting_ || (!is_open && !is_half))) {
    this->setting_ = reported;  // Confirmed, or changed at the thermostat
    this->is_half_sent_ = false;
    this->old_target_ = 0;
    this->save_();
  } else if (this->setting_.has_value() && (!is_open || cooling_changed)) {
    // It lost its setting, or the target is still to come as a second command. One that waits was made for the other
    // mode.
    if (is_open) {
      this->is_half_sent_ = true;
      this->old_target_ = reported.target;
    }
    this->send_setting_(*this->setting_);
    this->save_();
  } else if (is_open) {
    is_ignored = true;
  }

  this->current_temperature = static_cast<int16_t>(encode_uint16(measured[0], measured[1])) / 10.0f;
  this->current_humidity = measured[2];
  this->mode = reported.mode;
  this->target_temperature = reported.target / 2.0f;
  if (!output.empty() && output[0] != 0) {
    this->action = is_cooling ? climate::CLIMATE_ACTION_COOLING : climate::CLIMATE_ACTION_HEATING;
  } else {
    this->action = mode == MODE_OFF ? climate::CLIMATE_ACTION_OFF : climate::CLIMATE_ACTION_IDLE;
  }
  this->publish_state();
  return is_ignored;
}

}  // namespace esphome::homematicip
