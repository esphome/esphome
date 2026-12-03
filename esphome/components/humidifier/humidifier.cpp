#include "humidifier.h"
#include "esphome/core/controller_registry.h"

namespace esphome::humidifier {
void Humidifier::publish_state() {
  this->set_has_state(true);
  this->callbacks_.call();
#ifdef USE_CONTROLLER_REGISTRY
  ControllerRegistry::notify_humidifier_update(this);
#endif
}
}  // namespace esphome::humidifier
