#include "opentherm_number.h"

namespace esphome::opentherm {

ESPHOME_LOG_TAG(TAG, "opentherm.number");

void OpenthermNumber::control(float value) {
  this->publish_state(value);

#ifdef USE_OPENTHERM_NUMBER_PREFERENCES
  if (this->restore_value_)
    this->pref_.save(&value);
#endif
}

void OpenthermNumber::setup() {
  float value = this->initial_value_;
#ifdef USE_OPENTHERM_NUMBER_PREFERENCES
  if (this->restore_value_) {
    this->pref_ = this->make_entity_preference<float>();
    if (!this->pref_.load(&value)) {
      value = !std::isnan(this->initial_value_) ? this->initial_value_ : this->traits.get_min_value();
    }
  }
#endif
  this->publish_state(value);
}

void OpenthermNumber::dump_config() {
  LOG_NUMBER("", "OpenTherm Number", this);
  ESP_LOGCONFIG(TAG,
                "  Restore value: %d\n"
                "  Initial value: %.2f\n"
                "  Current value: %.2f",
                this->restore_value_, this->initial_value_, this->state);
}

}  // namespace esphome::opentherm
