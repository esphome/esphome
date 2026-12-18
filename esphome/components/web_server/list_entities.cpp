#include "list_entities.h"
#ifdef USE_WEBSERVER
#include "esphome/core/application.h"
#include "esphome/core/log.h"
#include "esphome/core/util.h"

#include "web_server.h"

namespace esphome::web_server {

void ListEntitiesIterator::send_all_(void *source, message_generator_t *generator) {
  this->session_->deferrable_send_state(source, true, generator);
}

// Every entity type sends its full state; media_player is not exposed over HTTP, so it is defined below
// NOLINTBEGIN(bugprone-macro-parentheses)
#pragma push_macro("USE_MEDIA_PLAYER")
#undef USE_MEDIA_PLAYER
#define ENTITY_TYPE_(type, singular, plural, count, upper) \
  bool ListEntitiesIterator::on_##singular(type *obj) { /* NOLINT(misc-definitions-in-headers) */ \
    this->send_all_(obj, WebServer::singular##_all_json_generator); \
    return true; \
  }
#define ENTITY_CONTROLLER_TYPE_(type, singular, plural, count, upper, callback) \
  ENTITY_TYPE_(type, singular, plural, count, upper)
#include "esphome/core/entity_types.h"
#undef ENTITY_TYPE_
#undef ENTITY_CONTROLLER_TYPE_
#pragma pop_macro("USE_MEDIA_PLAYER")
// NOLINTEND(bugprone-macro-parentheses)

#ifdef USE_MEDIA_PLAYER
bool ListEntitiesIterator::on_media_player(media_player::MediaPlayer *obj) { return true; }
#endif

}  // namespace esphome::web_server
#endif
