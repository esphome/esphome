#include "humidifier.h"

#include "esphome/core/controller_registry.h"
#include "esphome/core/log.h"

namespace esphome::humidifier {

ESPHOME_LOG_TAG(TAG, "humidifier");

static bool valid_humidity(float value) { return std::isfinite(value) && value >= 0 && value <= 100; }

HumidifierCall &HumidifierCall::set_mode(const char *mode, size_t len) {
  auto index = len == 0 ? optional<size_t>{} : this->parent_.traits.find_mode(mode, len);
  if (!index.has_value()) {
    ESP_LOGW(TAG, "%s: Unknown mode '%.*s'", LOG_STR_ARG(this->parent_.get_log_name()), (int) len, mode);
    this->mode_ = INVALID_MODE;
    return *this;
  }
  return this->set_mode_index(*index);
}

const char *HumidifierCall::get_mode() const {
  return this->has_mode() && this->mode_ < this->parent_.traits.get_modes().size()
             ? this->parent_.traits.get_modes()[this->mode_]
             : nullptr;
}

bool HumidifierCall::validate_() const {
  const auto &traits = this->parent_.traits;
  if (!std::isnan(this->target_humidity_)) {
    float target = this->target_humidity_;
    if (!valid_humidity(target) || target < traits.get_min_humidity() || target > traits.get_max_humidity())
      return false;
    float steps = (target - traits.get_min_humidity()) / traits.get_humidity_step();
    if (std::fabs(steps - std::round(steps)) > 1e-4f)
      return false;
  }
  return !this->has_mode() || this->mode_ < traits.get_modes().size();
}

void HumidifierCall::perform() {
  if (this->state_ == UNSET && std::isnan(this->target_humidity_) && !this->has_mode()) {
    ESP_LOGW(TAG, "%s: Ignoring empty command", LOG_STR_ARG(this->parent_.get_log_name()));
    return;
  }
  if (!this->validate_()) {
    ESP_LOGW(TAG, "%s: Rejected invalid command: on=%s target=%.1f%% mode=%d",
             LOG_STR_ARG(this->parent_.get_log_name()), ONOFFMAYBE(this->get_state()), this->target_humidity_,
             this->has_mode() ? static_cast<int>(this->mode_) : -1);
    return;
  }
  this->parent_.control(*this);
}

bool Humidifier::set_current_humidity(float current_humidity) {
  bool ok = std::isnan(current_humidity) || valid_humidity(current_humidity);
  if (!ok) {
    ESP_LOGW(TAG, "%s: Invalid current humidity %.1f%%, reporting unknown", LOG_STR_ARG(this->get_log_name()),
             current_humidity);
  }
  this->current_humidity_ = ok ? current_humidity : NAN;
  return ok;
}

bool Humidifier::set_target_humidity(float target_humidity) {
  bool ok = valid_humidity(target_humidity);
  if (!ok) {
    ESP_LOGW(TAG, "%s: Invalid target humidity %.1f%%, reporting unknown", LOG_STR_ARG(this->get_log_name()),
             target_humidity);
  }
  this->target_humidity_ = ok ? target_humidity : NAN;
  return ok;
}

bool Humidifier::set_mode(size_t index) {
  bool ok = index < this->traits.get_modes().size();
  if (!ok) {
    ESP_LOGW(TAG, "%s: Invalid mode %u, reporting unknown", LOG_STR_ARG(this->get_log_name()), (unsigned) index);
  }
  this->mode_ = ok ? static_cast<uint8_t>(index) : NO_MODE;
  return ok;
}

void log_humidifier(const char *tag, const char *prefix, const char *type, Humidifier *obj) {
  if (!log_entity_header(tag, prefix, type, obj)) {
    return;
  }
  LOG_ENTITY_ICON(tag, prefix, *obj);
  LOG_ENTITY_DEVICE_CLASS(tag, prefix, *obj);
  const auto &traits = obj->traits;
  ESP_LOGCONFIG(tag,
                "%s  Target humidity: %.0f%% to %.0f%%, step %.0f%%\n"
                "%s  Reports activity: %s",
                prefix, traits.get_min_humidity(), traits.get_max_humidity(), traits.get_humidity_step(), prefix,
                YESNO(traits.get_supports_active()));
  if (!traits.get_modes().empty()) {
    ESP_LOGCONFIG(tag, "%s  Modes:", prefix);
    for (const char *mode : traits.get_modes()) {
      ESP_LOGCONFIG(tag, "%s    - %s", prefix, mode);
    }
  }
}

void Humidifier::publish_state() {
  ESP_LOGV(TAG, "'%s' >> %s", LOG_STR_ARG(this->get_log_name()),
           this->has_state() ? ONOFF(this->is_on()) : LOG_STR_ARG(LOG_STR_UNKNOWN));
#if defined(USE_HUMIDIFIER) && defined(USE_CONTROLLER_REGISTRY)
  ControllerRegistry::notify_humidifier_update(this);
#endif
}

}  // namespace esphome::humidifier
