#include <gtest/gtest.h>

#include <type_traits>

#include "esphome/core/entity_base.h"

namespace esphome::testing {

// Entity lists are inline on MQTT builds, which always fill them; other builds keep the lazy pointer.
#ifdef USE_MQTT
static_assert(std::is_same_v<EntityCallbackManager<void(float)>, InlineCallbackManager<void(float)>>);
#else
static_assert(std::is_same_v<EntityCallbackManager<void(float)>, LazyCallbackManager<void(float)>>);
static_assert(sizeof(EntityCallbackManager<void(float)>) == sizeof(void *));
#endif

}  // namespace esphome::testing
