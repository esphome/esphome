#include "beca_bht002_climate.h"

#include <algorithm>
#include <cmath>

#include "esphome/core/log.h"

namespace esphome::beca_bht002 {

ESPHOME_LOG_TAG(TAG, "beca_bht002");

// Datapoints shared by the whole BHT-002 family
static constexpr uint8_t DP_POWER = 1;
static constexpr uint8_t DP_TARGET_TEMPERATURE = 2;
static constexpr uint8_t DP_CURRENT_TEMPERATURE = 3;
/// 1 = manual target temperature, 0 = weekly schedule
static constexpr uint8_t DP_MANUAL_MODE = 4;
static constexpr uint8_t DP_ECO = 5;

static constexpr uint32_t TICK_INTERVAL_MS = 1000;
static constexpr int32_t WEEK_MINUTES = 7 * 24 * 60;

static bool datapoint_flag(const tuya::TuyaDatapoint &datapoint) {
  return datapoint.type == tuya::TuyaDatapointType::BOOLEAN ? datapoint.value_bool : datapoint.value_enum != 0;
}

static bool same_value(float a, float b) { return a == b || (std::isnan(a) && std::isnan(b)); }

static uint8_t day_type(uint8_t weekday) {
  return static_cast<uint8_t>(weekday == 0   ? ScheduleDay::SCHEDULE_DAY_SUNDAY
                              : weekday == 6 ? ScheduleDay::SCHEDULE_DAY_SATURDAY
                                             : ScheduleDay::SCHEDULE_DAY_WORKDAYS);
}

/// Start of a period in minutes; the MCU reads 00:00 in the last period as the end of the day
static uint16_t period_start(const uint8_t *entry, uint8_t period) {
  const uint16_t start = entry[PERIOD_HOUR] * 60 + entry[PERIOD_MINUTE];
  return (period == SCHEDULE_PERIODS - 1 && start == 0) ? 24 * 60 : start;
}

void BecaBHT002Climate::setup() {
  this->parent_->register_listener(DP_POWER, [this](const tuya::TuyaDatapoint &datapoint) {
    const bool was_on = this->power_;
    this->power_ = datapoint.value_bool;
    // A thermostat switched on keeps its override until the next boundary, as one entering manual mode does
    if (this->power_ && !was_on)
      this->period_ = this->find_period_();
    this->update_state_();
  });
  this->parent_->register_listener(DP_TARGET_TEMPERATURE, [this](const tuya::TuyaDatapoint &datapoint) {
    const float target = this->decode_temperature_(datapoint.value_int);
    // A target changed on the thermostat's buttons starts a new override, as a target request does
    if (this->manual_mode_ && !same_value(target, this->manual_target_))
      this->period_ = this->find_period_();
    this->manual_target_ = target;
    this->update_state_();
  });
  this->parent_->register_listener(DP_CURRENT_TEMPERATURE, [this](const tuya::TuyaDatapoint &datapoint) {
    this->current_temperature = this->decode_temperature_(datapoint.value_int);
    this->update_state_();
  });
  this->parent_->register_listener(DP_MANUAL_MODE, [this](const tuya::TuyaDatapoint &datapoint) {
    this->mcu_reported_ = true;
    this->manual_mode_type_ = datapoint.type;
    const bool was_manual = this->manual_mode_;
    this->manual_mode_ = datapoint_flag(datapoint);
    // An override lasts until the next period boundary, even one begun right after a boundary the tick has not seen
    if (this->manual_mode_ && !was_manual)
      this->period_ = this->find_period_();
    this->update_state_();
  });
  this->parent_->register_listener(DP_ECO, [this](const tuya::TuyaDatapoint &datapoint) {
    this->eco_reported_ = true;
    this->eco_type_ = datapoint.type;
    this->eco_ = datapoint_flag(datapoint);
    this->update_state_();
  });
  this->parent_->register_listener(this->schedule_dp_,
                                   [this](const tuya::TuyaDatapoint &datapoint) { this->on_schedule_(datapoint); });

  if (this->heating_state_pin_ != nullptr) {
    this->heating_state_pin_->setup();
    this->heating_pin_state_ = this->heating_state_pin_->digital_read();
  }
  this->set_interval(TICK_INTERVAL_MS, [this]() { this->tick_(); });
}

void BecaBHT002Climate::dump_config() {
  LOG_CLIMATE("", "Beca BHT-002 Thermostat", this);
  ESP_LOGCONFIG(TAG,
                "  Schedule datapoint: %u\n  Temperature step: %.1f °C\n  Eco temperature: %.1f °C\n"
                "  Deadzone: %.1f °C\n  Switch back to schedule: %s",
                this->schedule_dp_, this->temperature_multiplier_, this->eco_temperature_, this->deadzone_,
                YESNO(this->switch_back_));
  LOG_PIN("  Heating state pin: ", this->heating_state_pin_);
}

climate::ClimateTraits BecaBHT002Climate::traits() {
  climate::ClimateTraits traits;
  traits.add_feature_flags(climate::CLIMATE_SUPPORTS_CURRENT_TEMPERATURE | climate::CLIMATE_SUPPORTS_ACTION);
  traits.set_supported_modes({climate::CLIMATE_MODE_OFF, climate::CLIMATE_MODE_HEAT, climate::CLIMATE_MODE_AUTO});
  traits.set_supported_presets({climate::CLIMATE_PRESET_NONE, climate::CLIMATE_PRESET_ECO});
  traits.set_visual_min_temperature(MIN_TEMPERATURE);
  traits.set_visual_max_temperature(MAX_TEMPERATURE);
  traits.set_visual_temperature_step(this->temperature_multiplier_);
  return traits;
}

void BecaBHT002Climate::control(const climate::ClimateCall &call) {
  if (!this->mcu_reported_) {
    ESP_LOGW(TAG, "The MCU has not reported its state yet, ignoring the request");
    return;
  }
  // Forced writes: the tuya component would drop a value equal to the MCU's last report, losing a reversal
  optional<bool> manual;
  if (auto target = call.get_target_temperature(); target.has_value()) {
    if (!std::isfinite(*target) || *target < MIN_TEMPERATURE || *target > MAX_TEMPERATURE) {
      ESP_LOGW(TAG, "Target temperature %.1f is outside %.0f-%.0f °C", *target, MIN_TEMPERATURE, MAX_TEMPERATURE);
    } else {
      auto raw = static_cast<uint32_t>(lroundf(*target / this->temperature_multiplier_));
      this->parent_->force_set_integer_datapoint_value(DP_TARGET_TEMPERATURE, raw);
      // A new target temperature ends schedule mode, as it does on the thermostat's own buttons
      manual = true;
    }
  }
  if (auto mode = call.get_mode(); mode.has_value()) {
    const bool on = *mode != climate::CLIMATE_MODE_OFF;
    this->parent_->force_set_boolean_datapoint_value(DP_POWER, on);
    if (on)
      manual = *mode == climate::CLIMATE_MODE_HEAT;
  }
  if (manual.has_value()) {
    // An explicit request starts a new override, even right after a boundary the tick has not seen
    if (*manual)
      this->period_ = this->find_period_();
    this->write_flag_(DP_MANUAL_MODE, this->manual_mode_type_, *manual);
  }
  if (auto preset = call.get_preset(); preset.has_value()) {
    if (this->eco_reported_) {
      this->write_flag_(DP_ECO, this->eco_type_, *preset == climate::CLIMATE_PRESET_ECO);
    } else {
      ESP_LOGW(TAG, "The MCU has not reported its eco state yet, ignoring the preset");
    }
  }
}

void BecaBHT002Climate::write_flag_(uint8_t datapoint, tuya::TuyaDatapointType type, bool value) {
  if (type == tuya::TuyaDatapointType::BOOLEAN) {
    this->parent_->force_set_boolean_datapoint_value(datapoint, value);
  } else {
    this->parent_->force_set_enum_datapoint_value(datapoint, value ? 1 : 0);
  }
}

float BecaBHT002Climate::decode_temperature_(int raw) const {
  // The MCU puts one signed byte into the 4-byte integer; temperatures below zero arrive as 0xF8..0xFF
  return (raw > INT8_MAX && raw <= UINT8_MAX ? raw - (UINT8_MAX + 1) : raw) * this->temperature_multiplier_;
}

void BecaBHT002Climate::on_schedule_(const tuya::TuyaDatapoint &datapoint) {
  if (datapoint.type != tuya::TuyaDatapointType::RAW || datapoint.value_raw.size() != SCHEDULE_LEN) {
    ESP_LOGW(TAG, "Datapoint %u is not a %u byte schedule", datapoint.id, SCHEDULE_LEN);
    return;
  }
  // A boundary that passed under the old schedule still ends an override; the new schedule itself never does
  this->update_period_();
  std::copy(datapoint.value_raw.begin(), datapoint.value_raw.end(), this->schedule_.begin());
  this->schedule_valid_ = true;
  this->period_ = this->find_period_();
  this->update_state_();
}

void BecaBHT002Climate::tick_() {
  if (this->heating_state_pin_ != nullptr)
    this->heating_pin_state_ = this->heating_state_pin_->digital_read();
#ifdef USE_TIME
  if (this->time_ != nullptr)
    this->update_period_();
#endif
  this->update_state_();
}

void BecaBHT002Climate::update_period_() {
  const int8_t period = this->find_period_();
  // A clock set back by less than half a week (a correction, the autumn DST change) crosses no boundary
  const int32_t moved = (this->week_minute_ - this->last_week_minute_ + WEEK_MINUTES) % WEEK_MINUTES;
  const bool forward = this->last_week_minute_ < 0 || moved < WEEK_MINUTES / 2;
  if (period == this->period_)
    return;
  // A manual override ends with the period it was made in, as on the original WThermostat firmware
  if (forward && this->switch_back_ && this->period_ >= 0 && period >= 0 && this->power_ && this->manual_mode_) {
    ESP_LOGD(TAG, "New schedule period, switching back to schedule mode");
    this->write_flag_(DP_MANUAL_MODE, this->manual_mode_type_, false);
  }
  this->period_ = period;
}

int8_t BecaBHT002Climate::find_period_() {
  this->last_week_minute_ = this->week_minute_;
  this->week_minute_ = -1;
#ifdef USE_TIME
  if (!this->schedule_valid_ || this->time_ == nullptr)
    return -1;
  const ESPTime now = this->time_->now();
  if (!now.is_valid())
    return -1;
  // ESPTime counts Sunday as 1. The MCU gets the same weekday from the tuya time sync, so both agree
  const uint8_t weekday = now.day_of_week - 1;
  const uint16_t minutes = now.hour * 60 + now.minute;
  this->week_minute_ = weekday * 24 * 60 + minutes;
  const uint8_t day = day_type(weekday);
  for (int8_t i = SCHEDULE_PERIODS - 1; i >= 0; i--) {
    const uint8_t *period = &this->schedule_[day * SCHEDULE_DAY_LEN + i * SCHEDULE_PERIOD_LEN];
    if (minutes >= period_start(period, i))
      return weekday * SCHEDULE_TOTAL_PERIODS + day * SCHEDULE_PERIODS + i;
  }
  // Before the first period of the day the last period of the day before still applies
  const uint8_t yesterday = (weekday + 6) % 7;
  return yesterday * SCHEDULE_TOTAL_PERIODS + day_type(yesterday) * SCHEDULE_PERIODS + SCHEDULE_PERIODS - 1;
#else
  return -1;
#endif
}

void BecaBHT002Climate::update_state_() {
  const auto mode = this->mode;
  const auto preset = this->preset;
  const auto action = this->action;
  const float target = this->target_temperature;
  this->mode = !this->power_        ? climate::CLIMATE_MODE_OFF
               : this->manual_mode_ ? climate::CLIMATE_MODE_HEAT
                                    : climate::CLIMATE_MODE_AUTO;
  this->preset = this->eco_ ? climate::CLIMATE_PRESET_ECO : climate::CLIMATE_PRESET_NONE;

  // The MCU does not report the schedule's target; without a schedule and a valid time it is unknown
  this->target_temperature =
      this->eco_                                 ? this->eco_temperature_
      : this->mode != climate::CLIMATE_MODE_AUTO ? this->manual_target_
      : this->period_ < 0
          ? NAN
          : this->decode_temperature_(
                this->schedule_[this->period_ % SCHEDULE_TOTAL_PERIODS * SCHEDULE_PERIOD_LEN + PERIOD_TEMPERATURE]);

  if (!this->power_) {
    this->heating_ = false;
    this->action = climate::CLIMATE_ACTION_OFF;
  } else if (this->heating_state_pin_ != nullptr) {
    this->action = this->heating_pin_state_ ? climate::CLIMATE_ACTION_HEATING : climate::CLIMATE_ACTION_IDLE;
  } else if (std::isnan(this->current_temperature) || std::isnan(this->target_temperature)) {
    this->action = climate::CLIMATE_ACTION_OFF;
  } else {
    // The MCU does not report its relay. Mirror its control: heat from target - deadzone up to target.
    const float low = this->target_temperature - this->deadzone_;
    this->heating_ =
        this->current_temperature <= low || (this->heating_ && this->current_temperature < this->target_temperature);
    this->action = this->heating_ ? climate::CLIMATE_ACTION_HEATING : climate::CLIMATE_ACTION_IDLE;
  }
  // Only a change is published, so an automation that writes the state back on every update cannot loop
  if (mode != this->mode || preset != this->preset || action != this->action ||
      !same_value(target, this->target_temperature) ||
      !same_value(this->published_current_, this->current_temperature)) {
    this->published_current_ = this->current_temperature;
    this->publish_state();
  }
}

}  // namespace esphome::beca_bht002
