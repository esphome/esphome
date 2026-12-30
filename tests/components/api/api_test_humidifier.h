#pragma once
#include "esphome/core/defines.h"
#if defined(USE_HOST) && defined(USE_HUMIDIFIER)

#include "esphome/components/humidifier/humidifier.h"

namespace esphome::api::testing {

// The humidifier test_humidifier_command.cpp sends commands to; it records what reaches control()
class APITestHumidifier final : public humidifier::Humidifier {
 public:
  explicit APITestHumidifier(uint32_t key) {
    static const char *const MODES[] = {"Silent", "Turbo"};
    this->set_modes(MODES);
    this->configure_entity_("Humidifier", key, 0);
  }
  int requests{0};
  humidifier::HumidifierCommand last_command;

 protected:
  void control(const humidifier::HumidifierCommand &command) override {
    this->requests++;
    this->last_command = command;
  }
};

}  // namespace esphome::api::testing
#endif
