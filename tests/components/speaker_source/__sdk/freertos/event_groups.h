#pragma once

#include "FreeRTOS.h"

using EventBits_t = uint32_t;
using EventGroupHandle_t = struct EventGroupDefinition *;

struct EventGroupDefinition {
  EventBits_t bits{0};
};

namespace event_group_test {
inline EventGroupDefinition *last_created = nullptr;
}  // namespace event_group_test

inline EventGroupHandle_t xEventGroupCreate() {
  auto *group = new EventGroupDefinition{};
  event_group_test::last_created = group;
  return group;
}

inline EventBits_t xEventGroupGetBits(EventGroupHandle_t group) { return group->bits; }

inline EventBits_t xEventGroupSetBits(EventGroupHandle_t group, EventBits_t bits) {
  group->bits |= bits;
  return group->bits;
}

inline EventBits_t xEventGroupClearBits(EventGroupHandle_t group, EventBits_t bits) {
  group->bits &= ~bits;
  return group->bits;
}

inline EventBits_t xEventGroupWaitBits(EventGroupHandle_t group, EventBits_t bits_to_wait, BaseType_t clear_on_exit,
                                       BaseType_t wait_for_all, TickType_t /*ticks_to_wait*/) {
  if (wait_for_all) {
    if ((group->bits & bits_to_wait) != bits_to_wait)
      return group->bits;
  } else if ((group->bits & bits_to_wait) == 0) {
    return group->bits;
  }
  const EventBits_t result = group->bits;
  if (clear_on_exit)
    group->bits &= ~bits_to_wait;
  return result;
}
