#include "component_iterator.h"

#include "esphome/core/application.h"

#ifdef USE_API
#include "esphome/components/api/api_server.h"
#endif
#ifdef USE_API_USER_DEFINED_ACTIONS
#include "esphome/components/api/user_services.h"
#endif

namespace esphome {

void ComponentIterator::begin(bool include_internal) {
  this->state_ = IteratorState::BEGIN;
  this->at_ = 0;
  this->include_internal_ = include_internal;
}

void ComponentIterator::advance_platform_() {
  this->state_ = static_cast<IteratorState>(static_cast<uint32_t>(this->state_) + 1);
  this->at_ = 0;
}

bool ComponentIterator::advance_step_() {
  // Read once so every case shares the loads (saves flash per entity type)
  const size_t at = this->at_;
  const bool skip_internal = !this->include_internal_;
  switch (this->state_) {
    case IteratorState::NONE:
      // not started
      return false;
    case IteratorState::BEGIN:
      if (!this->on_begin())
        return false;
      break;

// Entity iterator cases (generated from entity_types.h)
// NOLINTBEGIN(bugprone-macro-parentheses)
#define ENTITY_TYPE_(type, singular, plural, count, upper) \
  case IteratorState::upper: \
    if (at >= App.get_##plural().size()) \
      break; \
    return this->process_item_(App.get_##plural()[at], skip_internal, &ComponentIterator::on_##singular);
#define ENTITY_CONTROLLER_TYPE_(type, singular, plural, count, upper, callback) \
  ENTITY_TYPE_(type, singular, plural, count, upper)
#include "esphome/core/entity_types.h"
#undef ENTITY_TYPE_
#undef ENTITY_CONTROLLER_TYPE_
      // NOLINTEND(bugprone-macro-parentheses)

#ifdef USE_API_USER_DEFINED_ACTIONS
    case IteratorState::SERVICE: {
      const auto &services = api::global_api_server->get_user_services();
      if (at >= services.size())
        break;
      return this->process_item_(services[at], skip_internal, &ComponentIterator::on_service);
    }
#endif

#ifdef USE_CAMERA
    case IteratorState::CAMERA: {
      camera::Camera *camera_instance = camera::Camera::instance();
      if (camera_instance != nullptr && (!skip_internal || !camera_instance->is_internal()) &&
          !this->on_camera(camera_instance)) {
        return false;
      }
      break;
    }
#endif

    case IteratorState::MAX:
      if (this->on_end()) {
        this->state_ = IteratorState::NONE;
        return true;
      }
      return false;
  }
  // Step finished or list exhausted
  this->advance_platform_();
  return true;
}

bool ComponentIterator::on_end() { return true; }
bool ComponentIterator::on_begin() { return true; }
#ifdef USE_API_USER_DEFINED_ACTIONS
bool ComponentIterator::on_service(api::UserServiceDescriptor *service) { return true; }
#endif
#ifdef USE_CAMERA
bool ComponentIterator::on_camera(camera::Camera *camera) { return true; }
#endif
}  // namespace esphome
