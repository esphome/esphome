#include "template_number.h"
#include "esphome/core/log.h"

namespace esphome::template_ {

ESPHOME_LOG_TAG(TAG, "template.number");

void TemplateNumber::setup() {
  if (this->f_.has_value())
    return;

  float value = this->initial_value_;
#ifdef USE_TEMPLATE_NUMBER_PREFERENCES
  if (this->restore_value_) {
    this->pref_ = this->make_entity_preference<float>();
    if (!this->pref_.load(&value)) {
      value = !std::isnan(this->initial_value_) ? this->initial_value_ : this->traits.get_min_value();
    }
  }
#endif
  this->publish_state(value);
}

void TemplateNumber::update() {
  if (!this->f_.has_value())
    return;

  auto val = this->f_();
  if (val.has_value()) {
    this->publish_state(*val);
  }
}

void TemplateNumber::control(float value) {
#ifdef USE_TEMPLATE_NUMBER_SET_ACTION
  this->set_action_(value);
#endif

  if (this->optimistic_)
    this->publish_state(value);

#ifdef USE_TEMPLATE_NUMBER_PREFERENCES
  if (this->restore_value_)
    this->pref_.save(&value);
#endif
}
void TemplateNumber::dump_config() {
  LOG_NUMBER("", "Template Number", this);
  ESP_LOGCONFIG(TAG, "  Optimistic: %s", YESNO(this->optimistic_));
  LOG_UPDATE_INTERVAL(this);
}

}  // namespace esphome::template_
