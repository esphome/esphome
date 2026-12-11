#pragma once

#ifdef USE_ESP32

#include <memory>
#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "opentherm_protocol.h"

#ifdef USE_SENSOR
#include "esphome/components/sensor/sensor.h"
#endif

#ifdef USE_NUMBER
#include "esphome/components/number/number.h"
#include "esphome/core/preferences.h"
#endif

namespace esphome::opentherm_boiler {

// Emulates the boiler side of the OpenTherm protocol, so a thermostat or gateway talking
// OpenTherm sees a working boiler. The ISR/timer bit-level engine lives in opentherm_protocol.h; only
// the request/response logic below is specific to acting as the boiler.
class OpenthermBoilerHub : public Component {
 public:
  void set_in_pin(InternalGPIOPin *in_pin) { this->in_pin_ = in_pin; }
  void set_out_pin(InternalGPIOPin *out_pin) { this->out_pin_ = out_pin; }

  void set_fault(bool fault) { this->fault_ = fault; }
  void set_ch_active(bool active) { this->ch_active_ = active; }
  void set_dhw_active(bool active) { this->dhw_active_ = active; }
  void set_flame_active(bool active) { this->flame_active_ = active; }
  void set_modulation_level(float level);
  void set_boiler_temperature(float temperature);

  void set_dhw_present(bool present) { this->dhw_present_ = present; }
  void set_member_id(uint8_t member_id) { this->member_id_ = member_id; }
  void set_dhw_setpoint_bounds(int8_t min, int8_t max) {
    this->dhw_setpoint_min_ = min;
    this->dhw_setpoint_max_ = max;
    this->dhw_setpoint_ = max;
  }
  void set_max_ch_setpoint_bounds(int8_t min, int8_t max) {
    this->max_ch_setpoint_min_ = min;
    this->max_ch_setpoint_max_ = max;
    this->max_ch_setpoint_ = max;
  }

#ifdef USE_SENSOR
  void set_ch_setpoint_sensor(sensor::Sensor *ch_setpoint_sensor) { this->ch_setpoint_sensor_ = ch_setpoint_sensor; }
  void set_max_modulation_level_sensor(sensor::Sensor *sensor) { this->max_modulation_level_sensor_ = sensor; }
  void set_dhw_setpoint_sensor(sensor::Sensor *sensor) { this->dhw_setpoint_sensor_ = sensor; }
  void set_max_ch_setpoint_sensor(sensor::Sensor *sensor) { this->max_ch_setpoint_sensor_ = sensor; }
#endif

#ifdef USE_NUMBER
  void set_modulation_level_number(number::Number *modulation_level_number) {
    this->modulation_level_number_ = modulation_level_number;
  }
  void set_boiler_temperature_number(number::Number *boiler_temperature_number) {
    this->boiler_temperature_number_ = boiler_temperature_number;
  }
#endif

  float get_setup_priority() const override { return setup_priority::HARDWARE; }

  void setup() override;
  void loop() override;
  void dump_config() override;
  void on_shutdown() override;

 protected:
  // OpenTherm requires a responder to wait at least this long after the initiator's frame before replying.
  static constexpr uint32_t REPLY_DELAY_MS = 20;
  // Protocol version reported for ID125: the specification this component implements.
  static constexpr float OPENTHERM_VERSION = 2.2f;

  InternalGPIOPin *in_pin_{nullptr};
  InternalGPIOPin *out_pin_{nullptr};
  std::unique_ptr<OpenTherm> opentherm_;

  bool fault_{false};
  bool ch_active_{false};
  bool dhw_active_{false};
  bool flame_active_{false};
  float modulation_level_{0.0f};
  float boiler_temperature_{0.0f};

  // Boiler configuration (ID3) and the bounds this boiler accepts for the remote parameters (ID48/49).
  bool dhw_present_{false};
  uint8_t member_id_{0};
  int8_t dhw_setpoint_min_{40};
  int8_t dhw_setpoint_max_{60};
  int8_t max_ch_setpoint_min_{20};
  int8_t max_ch_setpoint_max_{80};

  // Values written by the thermostat and read back on request (ID14, ID56, ID57).
  float max_modulation_level_{100.0f};
  float dhw_setpoint_{60.0f};
  float max_ch_setpoint_{80.0f};

  // The response to send once REPLY_DELAY_MS has elapsed since the request that triggered it.
  bool pending_{false};
  OpenthermData pending_data_;
  uint32_t received_at_{0};

#ifdef USE_SENSOR
  sensor::Sensor *ch_setpoint_sensor_{nullptr};
  sensor::Sensor *max_modulation_level_sensor_{nullptr};
  sensor::Sensor *dhw_setpoint_sensor_{nullptr};
  sensor::Sensor *max_ch_setpoint_sensor_{nullptr};
#endif

#ifdef USE_NUMBER
  // Restore the simulated values across a reboot, and keep the number entities' displayed value
  // (otherwise "unknown" on boot) in step with them.
  number::Number *modulation_level_number_{nullptr};
  ESPPreferenceObject modulation_level_pref_;
  number::Number *boiler_temperature_number_{nullptr};
  ESPPreferenceObject boiler_temperature_pref_;
#endif

  // Turns a decoded request from the thermostat into the response to send back, in place.
  void build_response_(OpenthermData &data);
  // Answers a read or write of a remote parameter (ID56/ID57) bounded by [min, max]. A write within
  // the bounds is stored in `value` and acknowledged, and true is returned so the caller can publish it;
  // a write outside the bounds is answered DATA_INVALID, as the specification requires.
  bool handle_remote_parameter_(OpenthermData &data, int8_t min, int8_t max, float &value);
  // Reports and clears a gptimer failure, and marks the component failed: there is no point
  // retrying once the timer itself is broken.
  void handle_timer_error_();
};

}  // namespace esphome::opentherm_boiler

#endif  // USE_ESP32
