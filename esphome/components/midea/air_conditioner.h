#pragma once

#if (defined(USE_ARDUINO) && !defined(USE_RP2) && !defined(USE_LIBRETINY)) || defined(USE_ESP_IDF)

// MideaUART
#include <Appliance/AirConditioner/AirConditioner.h>

#include "esphome/core/defines.h"
#include "appliance_base.h"
#include "appliance_data.h"
#include "esphome/components/sensor/sensor.h"
#ifdef USE_BINARY_SENSOR
#include "esphome/components/binary_sensor/binary_sensor.h"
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

/// MideaUART air conditioner with the group data and status fields of midea-msmart
class Appliance : public dudanov::midea::ac::AirConditioner {
 public:
  /* Configuration, before setup() */
  void request_group(MideaGroup group) { this->polled_groups_ |= 1U << static_cast<uint8_t>(group); }
  void set_energy_format(MideaEnergyFormat format) { this->energy_format_ = format; }

  void dump_config() const;

  /* State */
  const ApplianceState &get_appliance_state() const { return this->state_; }
  /// True in the state callback of the reply that reported the values, so each reading is published once
  bool is_status_fresh() const { return this->fresh_status_; }
  bool is_fresh(MideaGroup group) const { return this->fresh_groups_ & (1U << static_cast<uint8_t>(group)); }

 protected:
  void m_onIdle() override;
  void queue_status_query_();
  bool queue_next_data_query_();
  void queue_group_query_(MideaGroup group);
  void on_query_failed_(uint8_t idx);
  void stop_group_(uint8_t idx);

  dudanov::midea::ResponseStatus read_group_(MideaGroup group, const dudanov::midea::FrameData &data);

  void publish_fresh_();

  ApplianceState state_{};
  uint8_t fresh_groups_{0};
  bool fresh_status_{false};
  uint8_t polled_groups_{0};
  uint8_t stopped_queries_{0};       // queries not sent any more, for dump_config()
  bool short_status_logged_{false};  // a status reply too short for the status fields was logged
  // Rounds in which a query got no reply, per group; QUERY_ANSWERED once it got one
  uint8_t failed_rounds_[static_cast<uint8_t>(MideaGroup::MIDEA_GROUP_COUNT)]{};
  // Index of the next group query; group queries alternate with the status query
  uint8_t next_query_{0};
  bool status_turn_{true};
  bool status_answered_{false};  // the last status query got a reply
  MideaEnergyFormat energy_format_{MideaEnergyFormat::MIDEA_ENERGY_FORMAT_BCD};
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
  void do_power_on() { this->base_.setPowerState(true); }
  void do_power_off() { this->base_.setPowerState(false); }
  void do_power_toggle() { this->base_.setPowerState(this->mode == ClimateMode::CLIMATE_MODE_OFF); }
  void set_supported_modes(ClimateModeMask modes) { this->supported_modes_ = modes; }
  void set_supported_swing_modes(ClimateSwingModeMask modes) { this->supported_swing_modes_ = modes; }
  void set_supported_presets(ClimatePresetMask presets) { this->supported_presets_ = presets; }

  /* Sensor and binary_sensor platforms */
  void set_energy_format(MideaEnergyFormat format) { this->base_.set_energy_format(format); }

 protected:
  void control(const ClimateCall &call) override;
  ClimateTraits traits() override;
  ClimateModeMask supported_modes_{};
  ClimateSwingModeMask supported_swing_modes_{};
  ClimatePresetMask supported_presets_{};
  void request_appliance_data_();
  void publish_appliance_state_();
  bool frost_protection_set_{false};
  DisplayControl display_control_{DisplayControl::DISPLAY_CONTROL_AUTO};
};

}  // namespace esphome::midea::ac

#endif  // USE_ARDUINO || USE_ESP_IDF
