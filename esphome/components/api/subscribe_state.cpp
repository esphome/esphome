#include "subscribe_state.h"
#ifdef USE_API
#include "api_connection.h"
#include "api_pb2.h"
#include "esphome/core/log.h"

namespace esphome::api {

// Entity handlers for types with a state message (generated from api_entity_types.h)
#define API_ENTITY_TYPE_(type, name, info)
#define API_STATE_ENTITY_TYPE_(type, name, info, state, callback) INITIAL_STATE_HANDLER(name, type, state)
#include "api_entity_types.h"
#undef API_ENTITY_TYPE_
#undef API_STATE_ENTITY_TYPE_

// event is an ENTITY_CONTROLLER_TYPE_ but has no state to send.
#ifdef USE_EVENT
bool InitialStateIterator::on_event(event::Event *entity) { return true; }
#endif

InitialStateIterator::InitialStateIterator(APIConnection *client) : client_(client) {}

}  // namespace esphome::api
#endif
