#pragma once

#include <cmath>

#include "esphome/core/component.h"
#include "esphome/core/log.h"
#include "esphome/components/humidifier/humidifier.h"

namespace esphome::fixture_humidifier {

ESPHOME_LOG_TAG(TAG, "fixture_humidifier");

class FixtureHumidifier final : public Component, public humidifier::Humidifier {
 public:
  FixtureHumidifier() {
    static const char *const MODES[] = {"Silent", "Turbo"};
    this->traits.set_modes(MODES);
    this->traits.set_supports_active(true);
  }

  void dump_config() override { LOG_HUMIDIFIER("", "Fixture Humidifier", this); }

 protected:
  // Optimistic: assumes the device took every field of the call
  void control(const humidifier::HumidifierCall &call) override {
    if (auto state = call.get_state())
      this->set_on(*state);
    if (!std::isnan(call.get_target_humidity()))
      this->set_target_humidity(call.get_target_humidity());
    if (call.has_mode())
      this->set_mode(call.get_mode_index());
    this->publish_state();
  }
};

}  // namespace esphome::fixture_humidifier
