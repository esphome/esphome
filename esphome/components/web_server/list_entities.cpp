#include "list_entities.h"
#ifdef USE_WEBSERVER
#include "esphome/core/application.h"
#include "esphome/core/hal.h"

#include "web_server.h"

#include <array>

namespace esphome::web_server {

namespace {

struct EntityTypeEntry {
  // Returns the entity as the void * its generator expects, or nullptr when it is internal and skipped
  void *(*get)(uint16_t index, bool include_internal);
  message_generator_t *generator;
  uint16_t count;
};

template<typename T, T *const *LIST> void *entity_at(uint16_t index, bool include_internal) {
  T *entity = LIST[index];
  return include_internal || !entity->is_internal() ? entity : nullptr;
}

// One row per entity type in entity_types.h; media_player is not exposed over HTTP
// NOLINTBEGIN(bugprone-macro-parentheses)
#pragma push_macro("USE_MEDIA_PLAYER")
#undef USE_MEDIA_PLAYER
constexpr uint8_t NUM_ENTITY_TYPES = 0
#define ENTITY_TYPE_(type, singular, plural, count, upper) +1
#define ENTITY_CONTROLLER_TYPE_(type, singular, plural, count, upper, callback) +1
#include "esphome/core/entity_types.h"
#undef ENTITY_TYPE_
#undef ENTITY_CONTROLLER_TYPE_
    ;

// std::array, as a config with no entities leaves the table empty
constexpr std::array<EntityTypeEntry, NUM_ENTITY_TYPES> ENTITY_TYPES PROGMEM = {{
#define ENTITY_TYPE_(type, singular, plural, count, upper) \
  {&entity_at<type, app_lists::APP_##upper##_LIST>, WebServer::singular##_all_json_generator, count},
#define ENTITY_CONTROLLER_TYPE_(type, singular, plural, count, upper, callback) \
  ENTITY_TYPE_(type, singular, plural, count, upper)
#include "esphome/core/entity_types.h"
#undef ENTITY_TYPE_
#undef ENTITY_CONTROLLER_TYPE_
}};
#pragma pop_macro("USE_MEDIA_PLAYER")
// NOLINTEND(bugprone-macro-parentheses)

}  // namespace

void ListEntitiesIterator::begin(bool include_internal) {
  this->state_ = 0;
  this->at_ = 0;
  this->include_internal_ = include_internal;
}

void ListEntitiesIterator::advance() {
  if constexpr (NUM_ENTITY_TYPES > 0) {
    if (this->state_ < NUM_ENTITY_TYPES) {
      const auto &entry = progmem_load(&ENTITY_TYPES[this->state_]);
      if (this->at_ >= entry.count) {
        this->state_++;
        this->at_ = 0;
        return;
      }
      void *source = entry.get(this->at_++, this->include_internal_);
      if (source != nullptr)
        this->session_->deferrable_send_state(source, true, entry.generator);
      return;
    }
  }
  this->state_ = STATE_NONE;
}

}  // namespace esphome::web_server
#endif
