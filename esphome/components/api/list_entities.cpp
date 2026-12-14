#include "list_entities.h"
#ifdef USE_API
#include "api_connection.h"
#include "api_pb2.h"
#include "esphome/core/application.h"
#include "esphome/core/log.h"
#include "esphome/core/util.h"
#ifdef USE_API_USER_DEFINED_ACTIONS
#include "user_services.h"
#endif

namespace esphome::api {

// Entity handlers (generated from api_entity_types.h)
#define API_ENTITY_TYPE_(type, name, info) LIST_ENTITIES_HANDLER(name, type, info)
#define API_STATE_ENTITY_TYPE_(type, name, info, state, callback) LIST_ENTITIES_HANDLER(name, type, info)
#include "api_entity_types.h"
#undef API_ENTITY_TYPE_
#undef API_STATE_ENTITY_TYPE_

bool ListEntitiesIterator::queue_(EntityBase *entity, uint16_t message_type, uint8_t estimated_size) {
  this->client_->schedule_message_(entity, message_type, estimated_size);
  return true;
}

// Special cases that don't follow the pattern
bool ListEntitiesIterator::on_end() {
  return this->queue_(nullptr, ListEntitiesDoneResponse::MESSAGE_TYPE, ListEntitiesDoneResponse::ESTIMATED_SIZE);
}

ListEntitiesIterator::ListEntitiesIterator(APIConnection *client) : client_(client) {}

#ifdef USE_API_USER_DEFINED_ACTIONS
// Yield after every Nth service; bounds direct (non-batched) writes per loop pass
static constexpr uint8_t SERVICE_YIELD_INTERVAL = 3;

bool ListEntitiesIterator::on_service(UserServiceDescriptor *service) {
  auto resp = service->encode_list_service_response();
  if (!this->client_->send_message(resp))
    return false;
  // at_ is this service's index
  if ((this->at_ + 1) % SERVICE_YIELD_INTERVAL == 0)
    this->yield_after_step_();
  return true;
}
#endif

}  // namespace esphome::api
#endif
