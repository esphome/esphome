#pragma once

#include "esphome/core/defines.h"

#ifdef USE_MQTT

#include "esphome/components/json/json_util.h"
#include "esphome/core/helpers.h"
#include "mqtt_const.h"

namespace esphome::mqtt {

template<size_t N>
inline void add_default_entity_id(JsonObject root, bool use_device_name, const char *component_type,
                                  const char *node_name, const char *object_id) {
  if (use_device_name) {
    char default_entity_id[N];
    buf_append_printf(default_entity_id, sizeof(default_entity_id), 0, "%s.%s_%s", component_type, node_name,
                      object_id);
    root[MQTT_DEFAULT_ENTITY_ID] = default_entity_id;
  }
}

}  // namespace esphome::mqtt

#endif
