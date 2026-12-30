#include "humidifier.h"
#include <limits>

#include "esphome/core/controller_registry.h"
#include "esphome/core/log.h"

namespace esphome::humidifier {

ESPHOME_LOG_TAG(TAG, "humidifier");

static void log_rejected(const LogString *name, const LogString *kind, const HumidifierCommand &command) {
  float target = command.target_humidity.value_or(std::numeric_limits<float>::quiet_NaN());
  const LogString *on = command.on.has_value() ? (*command.on ? LOG_STR("on") : LOG_STR("off")) : LOG_STR("none");
  if (command.mode.has_value()) {
    ESP_LOGW(TAG, "%s: Rejected %s: on=%s target=%.1f%% mode=%u", LOG_STR_ARG(name), LOG_STR_ARG(kind), LOG_STR_ARG(on),
             target, static_cast<unsigned>(*command.mode));
  } else {
    ESP_LOGW(TAG, "%s: Rejected %s: on=%s target=%.1f%% mode=none", LOG_STR_ARG(name), LOG_STR_ARG(kind),
             LOG_STR_ARG(on), target);
  }
}

bool Humidifier::set_humidity_range(uint8_t min, uint8_t max, uint8_t step) {
  if (!this->model_.set_humidity_range(min, max, step)) {
    ESP_LOGW(TAG, "%s: Ignoring invalid humidity range: min=%u max=%u step=%u", LOG_STR_ARG(this->get_log_name()),
             static_cast<unsigned>(min), static_cast<unsigned>(max), static_cast<unsigned>(step));
    return false;
  }
  return true;
}

bool Humidifier::set_current_humidity(float value) {
  bool valid = this->model_.set_current_humidity(value);
  if (!valid) {
    ESP_LOGW(TAG, "%s: Invalid current humidity %.1f%%, reporting unknown", LOG_STR_ARG(this->get_log_name()), value);
  }
  this->publish_state();
  return valid;
}

bool Humidifier::apply(const HumidifierCommand &command) {
  if (!command.on && !command.target_humidity && !command.mode) {
    ESP_LOGW(TAG, "%s: Ignoring empty command", LOG_STR_ARG(this->get_log_name()));
    return false;
  }
  if (!this->model_.validate(command)) {
    log_rejected(this->get_log_name(), LOG_STR("invalid command"), command);
    return false;
  }
  if (!this->can_control()) {
    ESP_LOGW(TAG, "%s: Control refused by platform", LOG_STR_ARG(this->get_log_name()));
    return false;
  }
  this->control(command);
  return true;
}

HumidifierPublishResult Humidifier::publish_confirmed_state(const HumidifierCommand &state) {
  bool applied = false;
  bool rejected = false;

  if (state.on) {
    HumidifierCommand on_command;
    on_command.on = state.on;
    if (this->model_.apply(on_command)) {
      applied = true;
    } else {
      log_rejected(this->get_log_name(), LOG_STR("confirmed on/off"), state);
      rejected = true;
    }
  }
  if (state.target_humidity) {
    HumidifierCommand target_command;
    target_command.target_humidity = state.target_humidity;
    if (this->model_.apply(target_command)) {
      applied = true;
    } else {
      // Do not keep an old setpoint as if the device had confirmed it.
      this->model_.clear_target_humidity();
      log_rejected(this->get_log_name(), LOG_STR("confirmed target humidity"), state);
      rejected = true;
    }
  }
  if (state.mode) {
    HumidifierCommand mode_command;
    mode_command.mode = state.mode;
    if (this->model_.apply(mode_command)) {
      applied = true;
    } else {
      this->model_.clear_mode();
      log_rejected(this->get_log_name(), LOG_STR("confirmed mode"), state);
      rejected = true;
    }
  }

  if (!applied && !rejected) {
    ESP_LOGW(TAG, "%s: Ignoring empty confirmed state", LOG_STR_ARG(this->get_log_name()));
    return HumidifierPublishResult::HUMIDIFIER_PUBLISH_RESULT_NONE;
  }
  // Only a confirmed on/off value makes the power state known; humidity-only updates must not
  // report an unknown humidifier as off to API clients.
  if (state.on) {
    this->set_has_state(true);
  }
  this->publish_state();
  if (rejected) {
    return applied ? HumidifierPublishResult::HUMIDIFIER_PUBLISH_RESULT_PARTIAL
                   : HumidifierPublishResult::HUMIDIFIER_PUBLISH_RESULT_REJECTED;
  }
  return HumidifierPublishResult::HUMIDIFIER_PUBLISH_RESULT_APPLIED;
}

void Humidifier::publish_state() {
#ifdef USE_CONTROLLER_REGISTRY
  ControllerRegistry::notify_humidifier_update(this);
#endif
}
}  // namespace esphome::humidifier
