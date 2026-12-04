#include "humidifier.h"
#include <limits>

#include "esphome/core/controller_registry.h"
#include "esphome/core/log.h"

namespace esphome::humidifier {

ESPHOME_LOG_TAG(TAG, "humidifier");

static void log_rejected(const char *kind, const HumidifierCommand &command) {
  float target = command.target_humidity.value_or(std::numeric_limits<float>::quiet_NaN());
  if (command.mode.has_value()) {
    ESP_LOGW(TAG, "Rejected %s: target=%.1f%% mode=%u", kind, target, static_cast<unsigned>(*command.mode));
  } else {
    ESP_LOGW(TAG, "Rejected %s: target=%.1f%% mode=none", kind, target);
  }
}

bool Humidifier::set_current_humidity(float value) {
  bool valid = this->model_.set_current_humidity(value);
  if (!valid) {
    ESP_LOGW(TAG, "Ignoring invalid current humidity %.1f%%", value);
  }
  this->publish_state();
  return valid;
}

bool Humidifier::apply(const HumidifierCommand &command) {
  if (!this->model_.validate(command)) {
    log_rejected("invalid command", command);
    return false;
  }
  if (!this->can_control()) {
    ESP_LOGW(TAG, "Humidifier control refused by platform");
    return false;
  }
  this->control(command);
  return true;
}

bool Humidifier::publish_confirmed_state(const HumidifierCommand &state) {
  if (!this->model_.apply(state)) {
    log_rejected("confirmed state", state);
    return false;
  }
  // Only a confirmed on/off value makes the power state known; humidity-only updates must not
  // report an unknown humidifier as off to API clients.
  if (state.on) {
    this->set_has_state(true);
  }
  this->publish_state();
  return true;
}

void Humidifier::publish_state() {
  this->callbacks_.call();
#ifdef USE_CONTROLLER_REGISTRY
  ControllerRegistry::notify_humidifier_update(this);
#endif
}
}  // namespace esphome::humidifier
