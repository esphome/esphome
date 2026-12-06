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

#ifdef USE_SENSOR
  void set_ch_setpoint_sensor(sensor::Sensor *ch_setpoint_sensor) { this->ch_setpoint_sensor_ = ch_setpoint_sensor; }
#endif

#ifdef USE_NUMBER
  void set_modulation_level_number(number::Number *modulation_level_number) {
    this->modulation_level_number_ = modulation_level_number;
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

  InternalGPIOPin *in_pin_{nullptr};
  InternalGPIOPin *out_pin_{nullptr};
  std::unique_ptr<OpenTherm> opentherm_;

  bool fault_{false};
  bool ch_active_{false};
  bool dhw_active_{false};
  bool flame_active_{false};
  float modulation_level_{0.0f};

  // The response to send once REPLY_DELAY_MS has elapsed since the request that triggered it.
  bool pending_{false};
  OpenthermData pending_data_;
  uint32_t received_at_{0};

#ifdef USE_SENSOR
  sensor::Sensor *ch_setpoint_sensor_{nullptr};
#endif

#ifdef USE_NUMBER
  // Restores the simulated modulation level across a reboot, and keeps the number entity's
  // displayed value (otherwise "unknown" on boot) in step with it.
  number::Number *modulation_level_number_{nullptr};
  ESPPreferenceObject modulation_level_pref_;
#endif

  // Turns a decoded request from the thermostat into the response to send back, in place.
  void build_response_(OpenthermData &data);
  // Reports and clears a gptimer failure, and marks the component failed: there is no point
  // retrying once the timer itself is broken.
  void handle_timer_error_();
};

}  // namespace esphome::opentherm_boiler

#endif  // USE_ESP32
