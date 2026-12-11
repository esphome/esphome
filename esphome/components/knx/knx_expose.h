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
  KnxExpose(KnxHub *hub, uint16_t address, Dpt dpt, float delta, bool send_on_boot)
      : hub_(hub), delta_(delta), address_(address), dpt_(dpt), send_on_boot_(send_on_boot) {}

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
    // Without send_on_boot the first state is where changes are counted from, not a change itself
    if (!this->send_on_boot_ && std::isnan(this->last_sent_)) {
      this->last_sent_ = value;
      return;
    }
    if (value != this->last_sent_ && !(std::abs(value - this->last_sent_) < this->delta_))
      this->resend();
  }

  /// Send the current value whether it changed or not. A value that cannot be sent now is sent by
  /// flush() once the transport can take it.
  void resend() {
    // Nothing is sent while the entity has no state
    this->unsent_ = !std::isnan(this->value_);
    if (!this->unsent_)
      return;
    if (this->hub_->can_send() && this->hub_->group_write(this->address_, this->dpt_, this->value_)) {
      this->last_sent_ = this->value_;
      this->unsent_ = false;
    } else {
      this->hub_->request_flush();
    }
  }

  /// Called by the hub, see KnxHub::register_expose(). Returns false to be called again.
  bool flush(FlushReason reason) {
    if (reason == FlushReason::FLUSH_REASON_LOST) {
      // The last value sent may be among the discarded telegrams; the next flush sends it again
      if (!std::isnan(this->last_sent_))
        this->unsent_ = true;
      return true;
    }
    if (this->unsent_ || (reason == FlushReason::FLUSH_REASON_STARTUP && this->send_on_boot_))
      this->resend();
    return !this->unsent_;
  }

  void on_telegram(const Telegram &t) {
    if (t.service == Service::SERVICE_READ && !std::isnan(this->value_))
      this->hub_->group_response(this->address_, this->dpt_, this->value_);
  }

 protected:
  KnxHub *hub_;
  float value_{NAN};
  float last_sent_{NAN};
  float delta_;
  uint16_t address_;
  Dpt dpt_;
  bool send_on_boot_;
  // The current value still has to be sent
  bool unsent_{false};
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
