#include "beca_bht002_climate.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#include "schedule_entities.h"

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
static constexpr uint32_t ECHO_TIMEOUT_MS = 5000;
static constexpr uint32_t ECHO_TIMEOUT_ID = 0;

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
#ifdef USE_BECA_BHT002_SWITCH
  // The switch cannot be inverted, so the option's value is the switch state
  if (this->switch_back_to_schedule_switch_ != nullptr)
    this->switch_back_to_schedule_switch_->restore(this->switch_back_);
#endif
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
  this->cancel_timeout(ECHO_TIMEOUT_ID);
  // A boundary that passed under the old schedule still ends an override; the new schedule itself never does
  this->update_period_();
  std::copy(datapoint.value_raw.begin(), datapoint.value_raw.end(), this->schedule_.begin());
  std::copy(this->schedule_.begin(), this->schedule_.end(), this->pending_.begin());
  this->schedule_valid_ = true;
  this->period_ = this->find_period_();
  this->publish_schedule_();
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

size_t BecaBHT002Climate::format_schedule_day_(ScheduleDay day, char *buf, size_t size) const {
  size_t pos = 0;
  const uint8_t *period = &this->schedule_[static_cast<uint8_t>(day) * SCHEDULE_DAY_LEN];
  for (uint8_t i = 0; i < SCHEDULE_PERIODS; i++, period += SCHEDULE_PERIOD_LEN) {
    if (i > 0)
      pos = buf_append_str(buf, size, pos, ", ");
    pos = buf_append_printf(buf, size, pos, "%02u:%02u %.1f", period[PERIOD_HOUR], period[PERIOD_MINUTE],
                            this->decode_temperature_(period[PERIOD_TEMPERATURE]));
  }
  return pos;
}

bool BecaBHT002Climate::temperature_steps_(float temperature, uint8_t &steps) const {
  if (!std::isfinite(temperature) || temperature < MIN_TEMPERATURE || temperature > MAX_TEMPERATURE)
    return false;
  const float exact = temperature / this->temperature_multiplier_;
  const float rounded = roundf(exact);
  // The MCU stores whole temperature steps only
  if (std::fabs(exact - rounded) > 0.01f)
    return false;
  steps = static_cast<uint8_t>(rounded);
  return true;
}

bool BecaBHT002Climate::check_schedule_known_() const {
  if (!this->schedule_valid_) {
    ESP_LOGW(TAG, "The MCU has not reported its schedule yet, cannot change it");
  }
  return this->schedule_valid_;
}

bool BecaBHT002Climate::parse_schedule_day_(const char *text, uint8_t *out) {
  const char *s = text;
  uint16_t last_start = 0;
  for (uint8_t i = 0; i < SCHEDULE_PERIODS; i++, out += SCHEDULE_PERIOD_LEN) {
    char *end;
    const auto hour = strtol(s, &end, 10);
    if (end == s || *end != ':' || hour < 0 || hour > 23)
      return false;
    s = end + 1;
    const auto minute = strtol(s, &end, 10);
    if (end == s || minute < 0 || minute > 59)
      return false;
    s = end;
    // "HH:MM 20.5" and "HH:MM=20.5" are both accepted
    while (*s == ' ' || *s == '=')
      s++;
    const float temperature = strtof(s, &end);
    if (end == s)
      return false;
    s = end;
    uint8_t steps;
    if (!this->temperature_steps_(temperature, steps))
      return false;
    out[PERIOD_MINUTE] = minute;
    out[PERIOD_HOUR] = hour;
    out[PERIOD_TEMPERATURE] = steps;
    const uint16_t start = period_start(out, i);
    if (start < last_start)
      return false;
    last_start = start;
    while (*s == ' ' || *s == ',' || *s == ';')
      s++;
  }
  return *s == '\0';
}

bool BecaBHT002Climate::set_schedule_day_text(ScheduleDay day, const std::string &value) {
  if (!this->check_schedule_known_())
    return false;
  uint8_t periods[SCHEDULE_DAY_LEN];
  if (!this->parse_schedule_day_(value.c_str(), periods)) {
    ESP_LOGW(TAG, "Invalid schedule '%s': expected six periods like '06:00 20.0, 08:00 15.0, ...' in time order",
             value.c_str());
#ifdef USE_BECA_BHT002_TEXT
    this->restore_([this, day] { this->publish_text_(day, true); });
#endif
    return false;
  }
  std::copy_n(periods, SCHEDULE_DAY_LEN, this->pending_.begin() + static_cast<uint8_t>(day) * SCHEDULE_DAY_LEN);
  this->write_schedule_();
  return true;
}

bool BecaBHT002Climate::set_schedule_period_start(ScheduleDay day, uint8_t period, optional<uint8_t> hour_opt,
                                                  optional<uint8_t> minute_opt) {
  if (!this->check_schedule_known_())
    return false;
  uint8_t *entry = &this->pending_[period_index(day, period) * SCHEDULE_PERIOD_LEN];
  const uint8_t hour = hour_opt.value_or(entry[PERIOD_HOUR]), minute = minute_opt.value_or(entry[PERIOD_MINUTE]);
  const uint8_t candidate[SCHEDULE_PERIOD_LEN] = {minute, hour};  // PERIOD_MINUTE, PERIOD_HOUR
  const uint16_t start = period_start(candidate, period);
  // Periods must stay in time order within their day type
  const bool before_previous = period > 0 && start < period_start(entry - SCHEDULE_PERIOD_LEN, period - 1);
  const bool after_next =
      period + 1 < SCHEDULE_PERIODS && start > period_start(entry + SCHEDULE_PERIOD_LEN, period + 1);
  if (hour > 23 || minute > 59 || before_previous || after_next) {
    ESP_LOGW(TAG, "Period %u of day type %u cannot start at %02u:%02u: it must stay between its neighbours", period + 1,
             static_cast<uint8_t>(day), hour, minute);
#ifdef USE_BECA_BHT002_DATETIME
    if (auto *time = this->schedule_times_[period_index(day, period)]; time != nullptr) {
      const uint8_t *current = &this->schedule_[period_index(day, period) * SCHEDULE_PERIOD_LEN];
      this->restore_([&] { time->publish(current[PERIOD_HOUR], current[PERIOD_MINUTE], true); });
    }
#endif
    return false;
  }
  entry[PERIOD_MINUTE] = minute;
  entry[PERIOD_HOUR] = hour;
  this->write_schedule_();
  return true;
}

bool BecaBHT002Climate::set_schedule_period_temperature(ScheduleDay day, uint8_t period, float temperature) {
  if (!this->check_schedule_known_())
    return false;
  uint8_t steps;
  if (!this->temperature_steps_(temperature, steps)) {
    ESP_LOGW(TAG, "%.1f °C is not a whole temperature step inside the thermostat's range", temperature);
#ifdef USE_BECA_BHT002_NUMBER
    if (auto *number = this->schedule_temperatures_[period_index(day, period)]; number != nullptr) {
      const uint8_t current = this->schedule_[period_index(day, period) * SCHEDULE_PERIOD_LEN + PERIOD_TEMPERATURE];
      this->restore_([&] { number->publish(current * this->temperature_multiplier_, true); });
    }
#endif
    return false;
  }
  this->pending_[period_index(day, period) * SCHEDULE_PERIOD_LEN + PERIOD_TEMPERATURE] = steps;
  this->write_schedule_();
  return true;
}

void BecaBHT002Climate::write_schedule_() {
  // The MCU takes only the complete schedule; its echo publishes it, so the entities show what the MCU holds
  this->parent_->force_set_raw_datapoint_value(this->schedule_dp_, this->pending_);
  // A write the MCU never echoes is dropped, so it cannot ride along with the next edit; the time covers the
  // tuya command queue, which waits up to 300 ms for every answer
  this->set_timeout(ECHO_TIMEOUT_ID, ECHO_TIMEOUT_MS, [this]() {
    ESP_LOGW(TAG, "The MCU did not confirm the schedule write");
    std::copy(this->schedule_.begin(), this->schedule_.end(), this->pending_.begin());
  });
}

#ifdef USE_BECA_BHT002_TEXT
void BecaBHT002Climate::publish_text_(ScheduleDay day, bool force) {
  text::Text *text = this->schedule_texts_[static_cast<uint8_t>(day)];
  if (text == nullptr)
    return;
  char buf[SCHEDULE_TEXT_LEN + 1];
  const size_t len = this->format_schedule_day_(day, buf, sizeof(buf));
  // An unchanged value is not published again, so an automation on one entity cannot re-trigger itself
  if (!force && text->has_state() && text->state.size() == len && memcmp(text->state.data(), buf, len) == 0)
    return;
  text->publish_state(buf, len);
}
#endif

void BecaBHT002Climate::publish_schedule_() {
#ifdef USE_BECA_BHT002_TEXT
  for (uint8_t day = 0; day < SCHEDULE_DAYS; day++)
    this->publish_text_(static_cast<ScheduleDay>(day), false);
#endif
#if defined(USE_BECA_BHT002_DATETIME) || defined(USE_BECA_BHT002_NUMBER)
  for (uint8_t i = 0; i < SCHEDULE_TOTAL_PERIODS; i++) {
    const uint8_t *entry = &this->schedule_[i * SCHEDULE_PERIOD_LEN];
#ifdef USE_BECA_BHT002_DATETIME
    if (this->schedule_times_[i] != nullptr)
      this->schedule_times_[i]->publish(entry[PERIOD_HOUR], entry[PERIOD_MINUTE], false);
#endif
#ifdef USE_BECA_BHT002_NUMBER
    if (this->schedule_temperatures_[i] != nullptr)
      this->schedule_temperatures_[i]->publish(entry[PERIOD_TEMPERATURE] * this->temperature_multiplier_, false);
#endif
  }
#endif
}

}  // namespace esphome::beca_bht002
