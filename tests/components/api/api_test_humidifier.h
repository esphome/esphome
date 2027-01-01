#pragma once
#include "esphome/core/defines.h"
#if defined(USE_HOST) && defined(USE_HUMIDIFIER)

#include <cmath>

#include "esphome/components/humidifier/humidifier.h"
#include "esphome/core/optional.h"

namespace esphome::api::testing {

// What a HumidifierCall carried to control(); the call itself refers to the entity and cannot be kept
struct ReceivedHumidifierCall {
  optional<bool> state;
  float target_humidity{NAN};
  int mode{-1};
};

// The humidifier test_humidifier_command.cpp sends commands to; it records what reaches control()
class APITestHumidifier final : public humidifier::Humidifier {
 public:
  explicit APITestHumidifier(uint32_t key) {
    static const char *const MODES[] = {"Silent", "Turbo"};
    this->traits.set_modes(MODES);
    this->configure_entity_("Humidifier", key, 0);
  }
  int requests{0};
  ReceivedHumidifierCall last_call;

 protected:
  void control(const humidifier::HumidifierCall &call) override {
    this->requests++;
    this->last_call = {call.get_state(), call.get_target_humidity(), call.has_mode() ? call.get_mode_index() : -1};
  }
};

}  // namespace esphome::api::testing
#endif
