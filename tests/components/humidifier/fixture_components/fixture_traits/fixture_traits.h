#pragma once
#include "esphome/core/component.h"
#include "esphome/components/number/number.h"
#include "esphome/components/select/select.h"

namespace esphome::fixture_traits {
class FixtureNumber : public number::Number, public Component {
 public:
  int calls{0};
  void setup() override {
    traits.set_step(0);
    set_timeout(300, [this]() {
      traits.set_min_value(30);
      traits.set_max_value(80);
      traits.set_step(5);
    });
  }
  float get_setup_priority() const override { return setup_priority::HARDWARE; }

 protected:
  void control(float value) override {
    calls++;
    publish_state(value);
  }
};
class FixtureSelect : public select::Select, public Component {
 public:
  int calls{0};
  void setup() override {
    traits.set_options({});
    set_timeout(300, [this]() { traits.set_options({"Silent", "Turbo"}); });
  }
  float get_setup_priority() const override { return setup_priority::HARDWARE; }

 protected:
  void control(const std::string &value) override {
    calls++;
    publish_state(value);
  }
};
}  // namespace esphome::fixture_traits
