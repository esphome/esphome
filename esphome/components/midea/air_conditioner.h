#pragma once

#if (defined(USE_ARDUINO) && !defined(USE_RP2) && !defined(USE_LIBRETINY)) || defined(USE_ESP_IDF)

// MideaUART
#include <Appliance/AirConditioner/AirConditioner.h>

#include <cmath>

#include "esphome/core/defines.h"
#include "appliance_base.h"
#include "appliance_data.h"
#include "held_control.h"
#include "esphome/components/sensor/sensor.h"
#ifdef USE_BINARY_SENSOR
#include "esphome/components/binary_sensor/binary_sensor.h"
#endif
#ifdef USE_SWITCH
#include "esphome/components/switch/switch.h"
#endif
#ifdef USE_SELECT
#include "esphome/components/select/select.h"
#endif
#ifdef USE_NUMBER
#include "esphome/components/number/number.h"
#endif

namespace esphome::midea::ac {

using sensor::Sensor;
using climate::ClimateCall;
using climate::ClimatePreset;
using climate::ClimateTraits;
using climate::ClimateMode;
using climate::ClimateSwingMode;
using climate::ClimateFanMode;
using climate::ClimateModeMask;
using climate::ClimateSwingModeMask;
using climate::ClimatePresetMask;

// How the display toggle reaches the appliance; the AUTO rules are in do_display_toggle()
enum class DisplayControl : uint8_t {
  DISPLAY_CONTROL_UART,  // always the UART request
  DISPLAY_CONTROL_AUTO,  // UART when the appliance reports it or no transmitter is built in, else IR
  DISPLAY_CONTROL_IR,    // always the IR remote, needs a transmitter
};

/// Status controls not yet confirmed by a status report, sent with the next 0x40 set status request
struct PendingStatus {
  enum : uint8_t {
    FAN_SPEED = 1 << 0,
    PURIFIER = 1 << 1,
    FAHRENHEIT = 1 << 2,
    TARGET_HUMIDITY = 1 << 3,
    AUX_HEAT_MODE = 1 << 4,
  };
  uint8_t fields{0};  // which of the values below are set
  uint8_t fan_speed{0};
  uint8_t target_humidity{0};
  bool purifier{false};
  bool fahrenheit{false};
  MideaAuxHeatMode aux_heat_mode{MideaAuxHeatMode::MIDEA_AUX_HEAT_MODE_OFF};
};

/// MideaUART air conditioner with the group data, properties and status fields of midea-msmart
class Appliance : public dudanov::midea::ac::AirConditioner {
 public:
  /* Configuration, before setup() */
  void request_group(MideaGroup group) { this->polled_groups_ |= 1U << static_cast<uint8_t>(group); }
  void request_property(MideaProperty prop) { this->polled_properties_ |= 1U << static_cast<uint8_t>(prop); }
  void set_energy_format(MideaEnergyFormat format) { this->energy_format_ = format; }
  void set_ieco_number(uint8_t number) { this->ieco_number_ = number; }

  void dump_config() const;

  /* State */
  const ApplianceState &get_appliance_state() const { return this->state_; }
  /// True in the state callback of the reply that reported the values, so each reading is published once
  bool is_status_fresh() const { return this->fresh_status_; }
  bool is_fresh(MideaGroup group) const { return this->fresh_groups_ & (1U << static_cast<uint8_t>(group)); }
  bool is_fresh(MideaProperty prop) const { return this->fresh_properties_ & (1U << static_cast<uint8_t>(prop)); }
  uint8_t get_property(MideaProperty prop) const { return this->property_values_[static_cast<uint8_t>(prop)]; }

  /* Climate controls; use these instead of control() and setPowerState(), so they are sent in order with the
   * controls below */
  void request_control(const dudanov::midea::ac::Control &control);
  void request_power(bool state);

  /* Controls sent with the 0x40 set status request */
  void set_fan_speed(uint8_t speed);
  void set_purifier(bool state);
  void set_fahrenheit(bool state);
  void set_target_humidity(uint8_t humidity);
  void set_aux_heat_mode(MideaAuxHeatMode mode);

  /* Controls sent with the 0xB0 set properties request */
  void set_property(MideaProperty prop, uint8_t value);
  void start_self_clean() { this->set_property(MideaProperty::MIDEA_PROPERTY_SELF_CLEAN, 1); }

 protected:
  void m_onIdle() override;
  void queue_status_query_();
  bool queue_next_data_query_();
  void queue_group_query_(MideaGroup group);
  void queue_properties_query_();
  void on_query_failed_(uint8_t slot);
  void stop_group_(uint8_t idx);

  dudanov::midea::ResponseStatus read_status_(dudanov::midea::FrameData data);
  dudanov::midea::ResponseStatus read_group_(MideaGroup group, const dudanov::midea::FrameData &data);
  dudanov::midea::ResponseStatus read_properties_(const dudanov::midea::FrameData &data);

  bool queue_next_control_();
  void send_climate_control_(const dudanov::midea::ac::Control &control);
  bool status_ready_() const;
  void set_pending_status_(uint8_t field);
  void queue_status_control_();
  void on_status_control_done_();
  void queue_properties_control_();

  void publish_fresh_();

  ApplianceState state_{};
  PendingStatus pending_status_{};
  HeldControl<dudanov::midea::ac::Control> held_control_{};
  uint8_t pending_property_values_[static_cast<uint8_t>(MideaProperty::MIDEA_PROPERTY_COUNT)]{};
  uint16_t pending_properties_{0};  // properties to write with the next 0xB0 set properties request
  uint8_t dirty_status_fields_{0};  // pending_status_ fields set since the last 0x40 request was built
  bool control_in_flight_{false};   // a 0x40 or 0xB0 request of these controls is queued or awaiting its reply
  uint8_t property_values_[static_cast<uint8_t>(MideaProperty::MIDEA_PROPERTY_COUNT)]{};
  uint16_t fresh_properties_{0};
  uint16_t polled_properties_{0};
  uint16_t failed_properties_{0};  // properties whose failed poll result was already logged
  uint8_t fresh_groups_{0};
  bool fresh_status_{false};
  uint8_t polled_groups_{0};
  uint8_t stopped_queries_{0};           // queries not sent any more, for dump_config()
  bool short_properties_logged_{false};  // a properties reply with fewer bytes than its entries need was logged
  bool short_status_logged_{false};      // a status reply too short for the status fields was logged
  // Rounds in which a query got no reply: one slot per group, then one for the properties; QUERY_ANSWERED once it got
  // one
  uint8_t failed_rounds_[static_cast<uint8_t>(MideaGroup::MIDEA_GROUP_COUNT) + 1]{};
  // Index of the next group or properties query; these alternate with the status query
  uint8_t next_query_{0};
  bool status_turn_{true};
  bool status_answered_{false};  // the last status query got a reply
  MideaEnergyFormat energy_format_{MideaEnergyFormat::MIDEA_ENERGY_FORMAT_BCD};
  uint8_t ieco_number_{1};
};

class AirConditioner final : public ApplianceBase<Appliance>, public climate::Climate {
  SUB_SENSORS((outdoor_temperature, "Outdoor Temperature"), (humidity_setpoint, "Humidity Setpoint"),
              (power_usage, "Power Usage"), (error_code, "Error Code"), (compressor_frequency, "Compressor Frequency"),
              (compressor_target_frequency, "Compressor Target Frequency"), (compressor_current, "Compressor Current"),
              (compressor_voltage, "Compressor Voltage"), (indoor_coil_temperature, "Indoor Coil Temperature"),
              (outdoor_coil_temperature, "Outdoor Coil Temperature"), (discharge_temperature, "Discharge Temperature"),
              (indoor_fan_speed, "Indoor Fan Speed"), (indoor_fan_target_speed, "Indoor Fan Target Speed"),
              (total_energy, "Total Energy"), (current_energy, "Current Energy"), (real_time_power, "Real Time Power"),
              (indoor_humidity, "Indoor Humidity"), (outdoor_fan_speed, "Outdoor Fan Speed"),
              (outdoor_unit_power, "Outdoor Unit Power"), (horizontal_louver_angle, "Horizontal Louver Angle"),
              (vertical_louver_angle, "Vertical Louver Angle"))
#ifdef USE_BINARY_SENSOR
  SUB_BINARY_SENSOR(defrost)
  SUB_BINARY_SENSOR(water_pump)
  SUB_BINARY_SENSOR(filter_alert)
  SUB_BINARY_SENSOR(display)
  SUB_BINARY_SENSOR(follow_me)
  SUB_BINARY_SENSOR(self_cleaning)
#endif
#ifdef USE_SWITCH
  SUB_SWITCH(purifier)
  SUB_SWITCH(fahrenheit)
  SUB_SWITCH(jet_cool)
  SUB_SWITCH(breeze_away)
  SUB_SWITCH(breezeless)
  SUB_SWITCH(out_silent)
  SUB_SWITCH(ieco)
  SUB_SWITCH(sound)
#endif
#ifdef USE_SELECT
  SUB_SELECT(aux_heat_mode)
  SUB_SELECT(vertical_swing_angle)
  SUB_SELECT(horizontal_swing_angle)
  SUB_SELECT(cascade)
  SUB_SELECT(fresh_air)
  SUB_SELECT(rate_select)
  SUB_SELECT(breeze_mode)
  SUB_SELECT(breeze_away_direction)
#endif
#ifdef USE_NUMBER
  SUB_NUMBER(fan_speed)
  SUB_NUMBER(target_humidity)
#endif

 public:
  void setup() override;
  void dump_config() override;
  void set_display_control(DisplayControl control) { this->display_control_ = control; }
  void on_status_change() override;

  /* ############### */
  /* ### ACTIONS ### */
  /* ############### */

  void do_follow_me(float temperature, bool use_fahrenheit, bool beeper = false);
  void do_display_toggle();
  void do_swing_step();
  void do_beeper_on() { this->set_beeper_feedback(true); }
  void do_beeper_off() { this->set_beeper_feedback(false); }
  void do_power_on() { this->base_.request_power(true); }
  void do_power_off() { this->base_.request_power(false); }
  void do_power_toggle() { this->base_.request_power(this->mode == ClimateMode::CLIMATE_MODE_OFF); }
  void set_supported_modes(ClimateModeMask modes) { this->supported_modes_ = modes; }
  void set_supported_swing_modes(ClimateSwingModeMask modes) { this->supported_swing_modes_ = modes; }
  void set_supported_presets(ClimatePresetMask presets) { this->supported_presets_ = presets; }

  /* Sensor, binary_sensor, switch, select, number and button platforms */
  void set_energy_format(MideaEnergyFormat format) { this->base_.set_energy_format(format); }
  void set_ieco_number(uint8_t number) { this->base_.set_ieco_number(number); }
  void set_rate_select_levels(uint8_t levels) { this->rate_select_levels_ = levels; }
  void control_purifier(bool state) { this->base_.set_purifier(state); }
  void control_fahrenheit(bool state) { this->base_.set_fahrenheit(state); }
  void control_property(MideaProperty prop, bool state) { this->base_.set_property(prop, state); }
  void control_aux_heat_mode(size_t index) { this->base_.set_aux_heat_mode(static_cast<MideaAuxHeatMode>(index)); }
  void control_select(MideaProperty prop, size_t index);
  void control_fan_speed(float speed) { this->base_.set_fan_speed(static_cast<uint8_t>(std::lround(speed))); }
  void control_target_humidity(float humidity) {
    this->base_.set_target_humidity(static_cast<uint8_t>(std::lround(humidity)));
  }
  void do_self_clean() { this->base_.start_self_clean(); }

 protected:
  void control(const ClimateCall &call) override;
  ClimateTraits traits() override;
  ClimateModeMask supported_modes_{};
  ClimateSwingModeMask supported_swing_modes_{};
  ClimatePresetMask supported_presets_{};
  void request_appliance_data_();
  void publish_appliance_state_();
#ifdef USE_SWITCH
  template<typename F> void for_each_property_switch_(F &&f);
#endif
#ifdef USE_SELECT
  template<typename F> void for_each_property_select_(F &&f);
#endif
  bool frost_protection_set_{false};
  uint8_t rate_select_levels_{5};
  uint16_t unmapped_logged_{0};  // properties whose reported value without a select option was already logged
  DisplayControl display_control_{DisplayControl::DISPLAY_CONTROL_AUTO};
};

}  // namespace esphome::midea::ac

#endif  // USE_ARDUINO || USE_ESP_IDF
