#pragma once

#include <cmath>

#include "esphome/core/defines.h"
#include "knx_hub.h"

#ifdef USE_BINARY_SENSOR
#include "esphome/components/binary_sensor/binary_sensor.h"
#endif
#ifdef USE_SENSOR
#include "esphome/components/sensor/sensor.h"
#endif
#ifdef USE_SWITCH
#include "esphome/components/switch/switch.h"
#endif

namespace esphome::knx {

/// Makes the state of a local entity available on a group address: sent when it changes, and in answer
/// to a read request.
class KnxExpose final {
 public:
  KnxExpose(KnxHub *hub, uint16_t address, Dpt dpt, float delta)
      : hub_(hub), delta_(delta), address_(address), dpt_(dpt) {}

#ifdef USE_BINARY_SENSOR
  void attach(binary_sensor::BinarySensor *entity) {
    // The plain state callback can be configured to skip the first state, which must be known here
    entity->add_full_state_callback([this](optional<bool> /*previous*/, optional<bool> state) {
      this->on_state(state.has_value() ? (*state ? 1.0f : 0.0f) : NAN);
    });
  }
#endif
#ifdef USE_SENSOR
  void attach(sensor::Sensor *entity) {
    entity->add_on_state_callback([this](float state) { this->on_state(state); });
  }
#endif
#ifdef USE_SWITCH
  void attach(switch_::Switch *entity) {
    entity->add_on_state_callback([this](bool state) { this->on_state(state ? 1.0f : 0.0f); });
  }
#endif

  void on_state(float value) {
    this->value_ = value;
    // A value that could not be sent stays "changed" and goes out with the next state
    if (value != this->last_sent_ && !(std::abs(value - this->last_sent_) < this->delta_))
      this->resend();
  }

  /// Send the current value whether it changed or not.
  void resend() {
    if (this->hub_->group_write(this->address_, this->dpt_, this->value_))
      this->last_sent_ = this->value_;
  }

  /// Send the current value after the transport came up. Returns false to be called again.
  bool announce() {
    if (std::isnan(this->value_))
      return true;  // no state yet; it is sent when the entity gets one
    this->resend();
    return this->last_sent_ == this->value_;
  }

  void on_telegram(const Telegram &t) {
    // Nothing is sent while the entity has no state
    if (t.service == Service::SERVICE_READ)
      this->hub_->group_response(this->address_, this->dpt_, this->value_);
  }

 protected:
  KnxHub *hub_;
  float value_{NAN};
  float last_sent_{NAN};
  float delta_;
  uint16_t address_;
  Dpt dpt_;
};

#ifdef USE_SWITCH
/// Lets write telegrams on a group address turn a local switch on and off.
class KnxSwitchCommand final {
 public:
  explicit KnxSwitchCommand(switch_::Switch *entity) : entity_(entity) {}

  void on_telegram(const Telegram &t) {
    float value;
    if (t.service != Service::SERVICE_WRITE || !KnxHub::decode_value(t, Dpt::DPT_1, value))
      return;
    if (value != 0.0f) {
      this->entity_->turn_on();
    } else {
      this->entity_->turn_off();
    }
  }

 protected:
  switch_::Switch *entity_;
};
#endif

}  // namespace esphome::knx
