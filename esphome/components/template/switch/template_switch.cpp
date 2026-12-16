#include "template_switch.h"
#include "esphome/core/log.h"

namespace esphome::template_ {

ESPHOME_LOG_TAG(TAG, "template.switch");

TemplateSwitch::TemplateSwitch() = default;

void TemplateSwitch::loop() {
  auto s = this->f_();
  if (s.has_value()) {
    this->publish_state(*s);
  }
}
void TemplateSwitch::write_state(bool state) {
  // Only the last action triggered can still run
  this->turn_on_action_.stop_action();
  this->turn_off_action_.stop_action();
  (state ? this->turn_on_action_ : this->turn_off_action_).trigger();

  if (this->optimistic_)
    this->publish_state(state);
}
bool TemplateSwitch::assumed_state() { return this->assumed_state_; }
float TemplateSwitch::get_setup_priority() const { return setup_priority::HARDWARE - 2.0f; }
void TemplateSwitch::setup() {
  if (!this->f_.has_value())
    this->disable_loop();

  this->restore();
}
void TemplateSwitch::dump_config() {
  LOG_SWITCH("", "Template Switch", this);
  ESP_LOGCONFIG(TAG, "  Optimistic: %s", YESNO(this->optimistic_));
}

}  // namespace esphome::template_
