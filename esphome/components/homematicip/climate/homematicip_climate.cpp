#include "homematicip_climate.h"

#include <algorithm>
#include <cmath>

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
static constexpr uint8_t IS_ACTIVE = 0x01;  // Only this bit, as 0x02 is also set after someone turned the dial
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
  Stored &stored = this->stored_;
  if (!this->preference_.load(&stored))
    stored = {NO_SETTING, false, true};
  this->is_changing_ |= stored.is_changing;
  if (!stored.is_lost)
    this->confirmed_ = stored.setting;
  if (this->setting_.has_value()) {  // An automation can set it before this
    this->save_();
  } else if (stored.is_lost) {
    this->lost_ = stored.setting;
  } else {
    this->setting_ = this->confirmed_;
  }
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
  this->update_unsent_();
  this->setting_ = setting;
  this->lost_ = NO_SETTING;
  this->send_next_(setting, {}, false);  // Someone may have turned it on meanwhile
  this->save_();
}

// Otherwise a report can also show an earlier command whose answer was lost
void HomematicIPClimate::update_unsent_() {
  if (!this->device_->has_waiting_command())
    this->is_change_unsent_ = this->setting_ == this->confirmed_ && this->lost_ == NO_SETTING;
}

void HomematicIPClimate::save_() {
  const Stored stored{this->setting_.value_or(this->lost_), this->is_changing_, !this->setting_.has_value()};
  if (stored == this->stored_)
    return;
  this->stored_ = stored;
  this->preference_.save(&stored);
  this->preference_.sync();  // The old one would be sent after a power failure
}

/// A lost command may have arrived all the same, and in the middle of a change the thermostat is off. If nothing else
/// changes, it reports that only after almost two hours.
void HomematicIPClimate::check_later_() {
  this->set_timeout(CHECK_TIMEOUT_ID, this->check_delay_ms_, [this]() {
    this->check_delay_ms_ = std::min(this->check_delay_ms_ * 2, MAX_CHECK_DELAY_MS);
    this->device_->request_status();
  });
}

/// Sends the next command on the way to the setting. Returns false if it was the last one.
bool HomematicIPClimate::send_next_(const Setting &setting, const Status &status, bool is_off) {
  const uint8_t channel = this->device_->state_channel();
  const bool is_cooling = setting.mode == climate::CLIMATE_MODE_COOL;
  Command next{COMMAND_SET_TARGET, channel, PARAMETER_TARGET, setting.target, PARAMETER_MODE, MODE_MANUAL};
  if (setting.mode == climate::CLIMATE_MODE_OFF) {
    next = {COMMAND_SET_TARGET, channel, PARAMETER_MODE, MODE_OFF};
  } else if (this->is_cooling_ != is_cooling) {
    // This and the target are two commands. If the second one is lost, the house must not be heated to the target for
    // cooling, so the thermostat is off in between.
    this->is_changing_ = true;
    if (is_off) {
      next = {COMMAND_SET_COOLING, channel, PARAMETER_COOLING, is_cooling ? COOLING_ON : COOLING_OFF};
    } else {
      next = {COMMAND_SET_TARGET, channel, PARAMETER_MODE, MODE_OFF};
    }
  }
  if (std::ranges::equal(next, status.command))
    return false;
  if (status.command.empty() || status.is_waiting) {
    this->device_->send_command(next);
  } else {
    this->device_->send_next_step(next);  // The thermostat is off until the change is complete
  }
  if (next[0] == COMMAND_SET_COOLING)
    this->is_cooling_.reset();  // It may arrive while its answer is lost
  return true;
}

bool HomematicIPClimate::on_status(const Status &status) {
  const uint8_t channel = this->device_->state_channel();
  const auto measured = status.find(VALUE_TYPE_CLIMATE, channel);
  const auto target = status.find(VALUE_TYPE_TARGET, channel);
  const auto cooling = status.find(VALUE_TYPE_ACTIVE, CHANNEL_COOLING);
  const auto output = status.find(VALUE_TYPE_ACTIVE, CHANNEL_OUTPUT);
  bool has_command = !status.command.empty();
  this->is_change_unsent_ &= this->device_->has_waiting_command();
  if (measured.empty() || target.empty()) {
    const bool is_lost = has_command && status.message.empty();
    if (is_lost) {
      if (this->lost_ == NO_SETTING)  // Not on the way back from another lost one
        this->lost_ = this->setting_.value_or(NO_SETTING);
      this->setting_ = this->confirmed_;  // Otherwise the lost one would be sent some time later
      this->save_();
    }
    // Without a setting, it may not even be paired yet. The hub hears from it when it is.
    if (status.message.empty() && (this->lost_ != NO_SETTING || (this->setting_.has_value() && !this->has_state())))
      this->check_later_();
    return has_command && !is_lost;  // This says nothing about the command
  }

  const bool is_cooling = cooling.empty() ? this->is_cooling_.value_or(false) : (cooling[0] & IS_ACTIVE) != 0;
  const uint8_t mode = target[0] & MODE_MASK;
  const bool is_off = mode == MODE_OFF;
  // Its own reports can be older than the last command, as it repeats them until they are answered
  const bool is_certain = status.is_reply() && (!has_command || status.is_answer);
  if (is_certain || this->is_cooling_.has_value())
    this->is_cooling_ = is_cooling;
  const bool follows_program = !is_off && mode != MODE_MANUAL;
  Setting reported{static_cast<uint8_t>(target[0] & TARGET_MASK),
                   is_cooling ? climate::CLIMATE_MODE_COOL : climate::CLIMATE_MODE_HEAT};
  if (is_off)  // It has no target then
    reported = {this->setting_.has_value() ? this->setting_->target : DEFAULT_TARGET, climate::CLIMATE_MODE_OFF};

  // Someone used the thermostat. Not once a change of the mode has begun, as half of it must not stay.
  const bool is_changed =
      reported.mode != this->mode || (!is_off && reported.target / 2.0f != this->target_temperature);
  if (is_changed && this->has_state() && status.is_new_report && status.is_waiting && !follows_program &&
      this->is_change_unsent_ && this->device_->drop_limited_command()) {
    has_command = false;
    this->is_changing_ = false;
    if (is_off)
      reported.target = lroundf(this->target_temperature * 2);  // Not that of the command
  }

  // Only a part of a setting arrived: it is still off, or got the target for cooling after a power failure
  const bool is_half = is_off ? this->is_changing_
                              : mode == MODE_MANUAL && !is_cooling &&
                                    this->lost_ == Setting{reported.target, climate::CLIMATE_MODE_COOL};
  if (is_half && !this->setting_.has_value() && this->lost_ != NO_SETTING)
    this->setting_ = this->lost_;  // There is nothing to return to

  bool is_ignored = false;
  if (this->setting_.has_value() && (follows_program || (reported != this->setting_ && (has_command || is_half)))) {
    // The command for cooling is only sent when it is off
    const bool is_certainly_off = is_off && (is_certain || (has_command && status.command[0] == COMMAND_SET_COOLING));
    this->update_unsent_();
    is_ignored = !this->send_next_(*this->setting_, status, is_certainly_off);
    this->save_();  // It may be turned off for a change
    if (has_command && (!is_ignored || (is_off && this->is_changing_)))
      return is_ignored;  // The next answer will show the new state
  } else {
    if (!follows_program)
      this->setting_ = this->confirmed_ = reported;  // Confirmed, or changed at the thermostat
    if (is_certain) {
      this->lost_ = NO_SETTING;
      this->is_changing_ = false;
      this->check_delay_ms_ = MIN_CHECK_DELAY_MS;
    }
    this->save_();
  }

  this->current_temperature = encode_value<int16_t>(measured.data()) / 10.0f;
  this->current_humidity = measured[2];
  this->mode = reported.mode;
  this->target_temperature = reported.target / 2.0f;
  if (!output.empty() && (output[0] & IS_ACTIVE) != 0) {
    this->action = is_cooling ? climate::CLIMATE_ACTION_COOLING : climate::CLIMATE_ACTION_HEATING;
  } else {
    this->action = is_off ? climate::CLIMATE_ACTION_OFF : climate::CLIMATE_ACTION_IDLE;
  }
  this->publish_state();
  return is_ignored;
}

}  // namespace esphome::homematicip
