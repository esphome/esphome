#pragma once

#include "esphome/core/component.h"
#include "esphome/components/humidifier/humidifier.h"

namespace esphome::fixture_humidifier {

class FixtureHumidifier final : public Component, public humidifier::Humidifier {
 public:
  FixtureHumidifier() {
    static const char *const MODES[] = {"Silent", "Turbo"};
    this->set_modes(MODES);
  }

 protected:
  void control(const humidifier::HumidifierCommand &command) override { this->publish_confirmed_state(command); }
};

}  // namespace esphome::fixture_humidifier
