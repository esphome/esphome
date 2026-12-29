#pragma once

#ifdef USE_ESP32

#include <memory>
#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "opentherm_protocol.h"

#ifdef USE_SENSOR
#include "esphome/components/sensor/sensor.h"
#endif

#ifdef USE_NUMBER
#include "esphome/components/number/number.h"
#endif

#ifdef USE_SWITCH
#include "esphome/components/switch/switch.h"
#endif

namespace esphome::opentherm_boiler {

// Emulates the boiler side of the OpenTherm protocol, so a thermostat or gateway talking
// OpenTherm sees a working boiler. The ISR/timer bit-level engine lives in opentherm_protocol.h; only
// the request/response logic below is specific to acting as the boiler.
class OpenthermBoilerHub : public Component {
#ifdef USE_NUMBER
  SUB_NUMBER(relative_modulation_level)
  SUB_NUMBER(boiler_temperature)
#endif
#ifdef USE_SWITCH
  SUB_SWITCH(fault)
  SUB_SWITCH(ch_active)
  SUB_SWITCH(dhw_active)
  SUB_SWITCH(flame_active)
#endif

 public:
  void set_in_pin(InternalGPIOPin *in_pin) { this->in_pin_ = in_pin; }
  void set_out_pin(InternalGPIOPin *out_pin) { this->out_pin_ = out_pin; }

  // Simulated values: each setter also updates the matching switch or number, when there is one.
  void set_fault(bool fault);
  void set_ch_active(bool active);
  void set_dhw_active(bool active);
  void set_flame_active(bool active);
  void set_modulation_level(float level);
  void set_boiler_temperature(float temperature);

  void set_dhw_present(bool present) { this->dhw_present_ = present; }
  void set_member_id(uint8_t member_id) { this->member_id_ = member_id; }

#ifdef USE_SENSOR
  void set_ch_setpoint_sensor(sensor::Sensor *ch_setpoint_sensor) { this->ch_setpoint_sensor_ = ch_setpoint_sensor; }
  void set_max_modulation_level_sensor(sensor::Sensor *sensor) { this->max_modulation_level_sensor_ = sensor; }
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

  // Boiler configuration (ID3).
  bool dhw_present_{false};
  uint8_t member_id_{0};

  // The response to send once REPLY_DELAY_MS has elapsed since the request that triggered it.
  bool pending_{false};
  OpenthermData pending_data_;
  uint32_t received_at_{0};

  RateLimiter<10000> bus_error_log_;

#ifdef USE_SENSOR
  sensor::Sensor *ch_setpoint_sensor_{nullptr};
  sensor::Sensor *max_modulation_level_sensor_{nullptr};
#endif

  // Turns a decoded request from the thermostat into the response to send back, in place.
  void build_response_(OpenthermData &data);
  // Reports and clears a gptimer failure, and marks the component failed: there is no point
  // retrying once the timer itself is broken.
  void handle_timer_error_();
};

}  // namespace esphome::opentherm_boiler

#endif  // USE_ESP32
