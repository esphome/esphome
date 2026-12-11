#pragma once

#include "esphome/core/component.h"
#include "esphome/components/humidifier/humidifier.h"

namespace esphome::fixture_humidifier {

class FixtureHumidifier : public Component, public humidifier::Humidifier {
 public:
  FixtureHumidifier() {
    static const char *const MODES[] = {"Silent", "Turbo"};
    this->set_modes(MODES, 2);
  }

  int requests{0};
  humidifier::HumidifierCommand pending;

 protected:
  void control(const humidifier::HumidifierCommand &command) override {
    this->pending = command;
    this->requests++;
    this->publish_confirmed_state(command);
  }
};

}  // namespace esphome::fixture_humidifier
