#include "entity_iterator.h"
#ifdef USE_API
#include "api_connection.h"
#include "api_pb2.h"
#include "api_server.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"

#include <array>
#ifdef USE_API_USER_DEFINED_ACTIONS
#include "user_services.h"
#endif

namespace esphome::api {

namespace {

struct EntityTypeEntry {
  EntityBase *(*get)(uint16_t index);
  uint16_t count;
  uint8_t info_type;
  uint8_t info_size;
  uint8_t state_type;  // 0 when the type has no state message
  uint8_t state_size;
};

template<typename T> struct AppListOf;
// NOLINTBEGIN(bugprone-macro-parentheses)
#define ENTITY_TYPE_(type, singular, plural, count, upper) \
  template<> struct AppListOf<type> { \
    static constexpr uint16_t COUNT = count; \
    static EntityBase *get(uint16_t index) { \
      return &static_cast<EntityBase &>(*app_lists::APP_##upper##_LIST[index]); \
    } \
  };
#define ENTITY_CONTROLLER_TYPE_(type, singular, plural, count, upper, callback) \
  ENTITY_TYPE_(type, singular, plural, count, upper)
#include "esphome/core/entity_types.h"
#undef ENTITY_TYPE_
#undef ENTITY_CONTROLLER_TYPE_
// NOLINTEND(bugprone-macro-parentheses)

#ifdef USE_CAMERA
// The camera is a singleton that may not be constructed; a null entry is skipped
template<> struct AppListOf<camera::Camera> {
  static constexpr uint16_t COUNT = 1;
  static EntityBase *get(uint16_t /*index*/) { return camera::Camera::instance(); }
};
#endif

// NOLINTBEGIN(bugprone-macro-parentheses)
constexpr uint8_t NUM_ENTITY_TYPES = 0
#define API_ENTITY_TYPE_(type, name, info) +1
#define API_STATE_ENTITY_TYPE_(type, name, info, state, callback) +1
#include "api_entity_types.h"
#undef API_ENTITY_TYPE_
#undef API_STATE_ENTITY_TYPE_
    ;

// std::array, as a config with no entities leaves the table empty
constexpr std::array<EntityTypeEntry, NUM_ENTITY_TYPES> ENTITY_TYPES PROGMEM = {{
#define API_ENTITY_TYPE_(type, name, info) \
  {&AppListOf<type>::get, AppListOf<type>::COUNT, info::MESSAGE_TYPE, info::ESTIMATED_SIZE, 0, 0},
#define API_STATE_ENTITY_TYPE_(type, name, info, state, callback) \
  {&AppListOf<type>::get, AppListOf<type>::COUNT, info::MESSAGE_TYPE, \
   info::ESTIMATED_SIZE,  state::MESSAGE_TYPE,    state::ESTIMATED_SIZE},
#include "api_entity_types.h"
#undef API_ENTITY_TYPE_
#undef API_STATE_ENTITY_TYPE_
}};
// NOLINTEND(bugprone-macro-parentheses)
#ifdef USE_API_USER_DEFINED_ACTIONS
constexpr uint8_t STATE_SERVICES = NUM_ENTITY_TYPES;
// Yield after every Nth service; bounds direct (non-batched) writes per loop pass
constexpr uint8_t SERVICE_YIELD_INTERVAL = 3;
#endif

}  // namespace

void EntityIterator::begin(bool list_entities) {
  this->state_ = 0;
  this->at_ = 0;
  this->list_entities_ = list_entities;
}

EntityIterator::StepResult EntityIterator::advance_step_() {
  if constexpr (NUM_ENTITY_TYPES > 0) {
    if (this->state_ < NUM_ENTITY_TYPES) {
      const auto &entry = progmem_load(&ENTITY_TYPES[this->state_]);
      const uint8_t message_type = this->list_entities_ ? entry.info_type : entry.state_type;
      if (message_type == 0 || this->at_ >= entry.count) {
        this->next_state_();
        return StepResult::STEP_RESULT_NEXT;
      }
      EntityBase *entity = entry.get(this->at_);
      if (entity != nullptr && !entity->is_internal()) {
        if (this->list_entities_) {
          // A refused append drops the client; stop before a later step allocates on the exhausted heap
          if (!this->client_->schedule_message_(entity, message_type, entry.info_size))
            return StepResult::STEP_RESULT_BLOCKED;
        } else if (!this->client_->send_message_smart_(entity, message_type, entry.state_size)) {
          return StepResult::STEP_RESULT_BLOCKED;
        }
      }
      this->at_++;
      return StepResult::STEP_RESULT_NEXT;
    }
  }
#ifdef USE_API_USER_DEFINED_ACTIONS
  if (this->state_ == STATE_SERVICES) {
    const auto &services = this->client_->parent_->get_user_services();
    if (!this->list_entities_ || this->at_ >= services.size()) {
      this->next_state_();
      return StepResult::STEP_RESULT_NEXT;
    }
    auto resp = services[this->at_]->encode_list_service_response();
    if (!this->client_->send_message(resp))
      return StepResult::STEP_RESULT_BLOCKED;
    this->at_++;
    return this->at_ % SERVICE_YIELD_INTERVAL == 0 ? StepResult::STEP_RESULT_YIELD : StepResult::STEP_RESULT_NEXT;
  }
#endif
  // End: list mode closes with ListEntitiesDoneResponse
  if (this->list_entities_) {
    this->client_->schedule_message_(nullptr, ListEntitiesDoneResponse::MESSAGE_TYPE,
                                     ListEntitiesDoneResponse::ESTIMATED_SIZE);
  }
  this->state_ = STATE_NONE;
  return StepResult::STEP_RESULT_NEXT;
}

}  // namespace esphome::api
#endif
