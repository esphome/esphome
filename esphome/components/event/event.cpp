#include "event.h"
#include "esphome/core/defines.h"
#include "esphome/core/controller_registry.h"
#include "esphome/core/log.h"

namespace esphome::event {

ESPHOME_LOG_TAG(TAG, "event");

void Event::trigger(const char *event_type) {
  // Linear search with strcmp - faster than std::set for small datasets (1-5 items typical)
  const size_t count = this->types_.size();
  size_t index = 0;
  while (index < count && strcmp(this->types_[index], event_type) != 0)
    index++;
  if (index == count) {
    ESP_LOGE(TAG, "'%s': invalid event type for trigger(): %s", LOG_STR_ARG(this->get_log_name()), event_type);
    return;
  }
  this->last_event_type_index_ = index;
  const char *found = this->types_[index];
  ESP_LOGV(TAG, "'%s' >> '%s'", LOG_STR_ARG(this->get_log_name()), found);
  this->event_callback_.call(StringRef(found));
#if defined(USE_EVENT) && defined(USE_CONTROLLER_REGISTRY)
  ControllerRegistry::notify_event(this);
#endif
}

void Event::set_event_types_copy_(const char *const *event_types, size_t count) {
  this->types_.assign_copy(event_types, count);
  this->last_event_type_index_ = NO_EVENT;  // Reset when types change
}

}  // namespace esphome::event
