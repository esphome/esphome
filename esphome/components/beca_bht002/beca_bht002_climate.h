#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "esphome/components/climate/climate.h"
#include "esphome/components/tuya/tuya.h"
#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/core/gpio.h"
#include "esphome/core/optional.h"

#ifdef USE_BECA_BHT002_SWITCH
#include "esphome/components/switch/switch.h"
#endif
#ifdef USE_BECA_BHT002_TEXT
#include "esphome/components/text/text.h"
#endif
#ifdef USE_TIME
#include "esphome/components/time/real_time_clock.h"
#endif

namespace esphome::beca_bht002 {

class ScheduleTime;
class ScheduleTemperature;

/// Day types the MCU keeps a schedule for, in the order of the raw schedule datapoint
enum class ScheduleDay : uint8_t {
  SCHEDULE_DAY_WORKDAYS = 0,
  SCHEDULE_DAY_SATURDAY = 1,
  SCHEDULE_DAY_SUNDAY = 2,
};

// The schedule is one 54-byte datapoint: 3 day types x 6 periods x {minute, hour, temperature steps}, periods in
// time order, 00:00 in the last period meaning the end of the day; the MCU only takes the whole datapoint
static constexpr uint8_t SCHEDULE_DAYS = 3;
static constexpr uint8_t SCHEDULE_PERIODS = 6;
static constexpr uint8_t SCHEDULE_TOTAL_PERIODS = SCHEDULE_DAYS * SCHEDULE_PERIODS;
static constexpr uint8_t SCHEDULE_PERIOD_LEN = 3;
static constexpr uint8_t SCHEDULE_DAY_LEN = SCHEDULE_PERIODS * SCHEDULE_PERIOD_LEN;
static constexpr uint8_t SCHEDULE_LEN = SCHEDULE_DAYS * SCHEDULE_DAY_LEN;
static constexpr uint8_t PERIOD_MINUTE = 0;
static constexpr uint8_t PERIOD_HOUR = 1;
static constexpr uint8_t PERIOD_TEMPERATURE = 2;
static constexpr float MIN_TEMPERATURE = 5.0f;
static constexpr float MAX_TEMPERATURE = 35.0f;
static constexpr size_t SCHEDULE_TEXT_LEN = SCHEDULE_PERIODS * 10 + (SCHEDULE_PERIODS - 1) * 2;

/// Beca/Moes BHT-002 thermostat. Its MCU runs the heating itself; this class mirrors the MCU state through the
/// Tuya serial component and adds what the MCU does not report: the schedule's target and the relay state.
class BecaBHT002Climate final : public climate::Climate, public Component {
 public:
  explicit BecaBHT002Climate(tuya::Tuya *parent) : parent_(parent) {}

  void setup() override;
  void dump_config() override;

#ifdef USE_TIME
  void set_time(time::RealTimeClock *time) { this->time_ = time; }
#endif
  void set_heating_state_pin(GPIOPin *pin) { this->heating_state_pin_ = pin; }
  void set_schedule_datapoint(uint8_t datapoint) { this->schedule_dp_ = datapoint; }
  void set_temperature_multiplier(float multiplier) { this->temperature_multiplier_ = multiplier; }
  void set_eco_temperature(float temperature) { this->eco_temperature_ = temperature; }
  void set_deadzone(float deadzone) { this->deadzone_ = deadzone; }
  void set_switch_back_to_schedule(bool enabled) {
    if (enabled && !this->switch_back_)      // enabled right after a boundary the tick has not seen: a running
      this->period_ = this->find_period_();  // override still lasts to the next one
    this->switch_back_ = enabled;
  }

#ifdef USE_BECA_BHT002_SWITCH
  SUB_SWITCH(switch_back_to_schedule)
#endif
#ifdef USE_BECA_BHT002_TEXT
  void set_schedule_text(ScheduleDay day, text::Text *text) { this->schedule_texts_[static_cast<uint8_t>(day)] = text; }
#endif
#ifdef USE_BECA_BHT002_DATETIME
  void set_schedule_time(ScheduleDay day, uint8_t period, ScheduleTime *entity) {
    this->schedule_times_[period_index(day, period)] = entity;
  }
#endif
#ifdef USE_BECA_BHT002_NUMBER
  void set_schedule_temperature(ScheduleDay day, uint8_t period, ScheduleTemperature *entity) {
    this->schedule_temperatures_[period_index(day, period)] = entity;
  }
#endif
  /// Parse one day type's schedule text and send the whole schedule to the MCU. Returns false when it is invalid.
  bool set_schedule_day_text(ScheduleDay day, const std::string &value);
  /// Move the start of one period; it must stay between its neighbours. A field left out keeps its pending
  /// value. Returns false when refused.
  bool set_schedule_period_start(ScheduleDay day, uint8_t period, optional<uint8_t> hour, optional<uint8_t> minute);
  /// Change the temperature of one period. Returns false when the value is not a whole temperature step in range.
  bool set_schedule_period_temperature(ScheduleDay day, uint8_t period, float temperature);

  static constexpr uint8_t period_index(ScheduleDay day, uint8_t period) {
    return static_cast<uint8_t>(day) * SCHEDULE_PERIODS + period;
  }

 protected:
  void control(const climate::ClimateCall &call) override;
  climate::ClimateTraits traits() override;

  void on_schedule_(const tuya::TuyaDatapoint &datapoint);
  void tick_();
  /// Follow the clock into the current period; ends a manual override when the option is on
  void update_period_();
  void update_state_();
  /// Write a bool-or-enum datapoint in the type the MCU reported for it
  void write_flag_(uint8_t datapoint, tuya::TuyaDatapointType type, bool value);
  /// Republish a refused edit's confirmed value; a retry from the entity's own callback does not recurse
  template<typename F> void restore_(F publish) {
    if (this->restoring_)
      return;
    this->restoring_ = true;
    publish();
    this->restoring_ = false;
  }
  float decode_temperature_(int raw) const;
  /// The period active now as weekday x 18 + slot (another day is another period), -1 without schedule or time
  int8_t find_period_();
  size_t format_schedule_day_(ScheduleDay day, char *buf, size_t size) const;
  bool parse_schedule_day_(const char *text, uint8_t *out);
  /// Whole temperature steps for a temperature inside the thermostat's range, or false
  bool temperature_steps_(float temperature, uint8_t &steps) const;
  bool check_schedule_known_() const;
  void write_schedule_();
  void publish_schedule_();
#ifdef USE_BECA_BHT002_TEXT
  /// Publish one day type's text; force publishes an unchanged value, to reset a rejected edit
  void publish_text_(ScheduleDay day, bool force);
#endif

  tuya::Tuya *parent_;
#ifdef USE_TIME
  time::RealTimeClock *time_{nullptr};
#endif
  GPIOPin *heating_state_pin_{nullptr};
#ifdef USE_BECA_BHT002_TEXT
  std::array<text::Text *, SCHEDULE_DAYS> schedule_texts_{};
#endif
#ifdef USE_BECA_BHT002_DATETIME
  std::array<ScheduleTime *, SCHEDULE_TOTAL_PERIODS> schedule_times_{};
#endif
#ifdef USE_BECA_BHT002_NUMBER
  std::array<ScheduleTemperature *, SCHEDULE_TOTAL_PERIODS> schedule_temperatures_{};
#endif
  float temperature_multiplier_{0.5f};
  float eco_temperature_{20.0f};
  float deadzone_{1.0f};
  float manual_target_{NAN};
  float published_current_{NAN};  // at the last publish, to publish only changes
  /// The schedule as the MCU last reported it; all state comes from this copy
  std::array<uint8_t, SCHEDULE_LEN> schedule_{};
  /// The schedule with the edits not yet echoed by the MCU; sized once, it is the payload of every write
  std::vector<uint8_t> pending_ = std::vector<uint8_t>(SCHEDULE_LEN);
  int32_t week_minute_{-1}, last_week_minute_{-1};  // minute of the week at the last two period lookups
  int8_t period_{-1};                               // as find_period_() gives it; the slot is period_ % 18
  uint8_t schedule_dp_{101};
  /// The MCU reports these as bool on some units and as enum on others; answer in kind
  tuya::TuyaDatapointType manual_mode_type_{tuya::TuyaDatapointType::ENUM};
  tuya::TuyaDatapointType eco_type_{tuya::TuyaDatapointType::BOOLEAN};
  bool schedule_valid_{false};
  bool mcu_reported_{false};
  bool eco_reported_{false};
  bool restoring_{false};
  bool power_{false};
  bool manual_mode_{false};
  bool eco_{false};
  bool heating_{false};
  bool heating_pin_state_{false};
  bool switch_back_{false};
};

}  // namespace esphome::beca_bht002
