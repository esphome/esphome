#pragma once

#include "esphome/core/defines.h"
#ifdef USE_API
#include "esphome/core/helpers.h"

#include <cstddef>
#include <cstdint>

namespace esphome::api {

class APIConnection;

/// Walks every entity, then the user services, for one client. In list mode it queues each
/// ListEntities*Response and ends with ListEntitiesDoneResponse; in state mode it sends the
/// state of each entity type that has one. Driven by one table, not a callback per type.
class EntityIterator final {
 public:
  explicit EntityIterator(APIConnection *client) : client_(client) {}

  void begin(bool list_entities);
  /// Run up to max_steps steps; stops early when done or when a send is refused (retried on the next call).
  ESPHOME_ALWAYS_INLINE void try_advance(size_t max_steps) {
    for (size_t steps = 0; steps < max_steps && !this->completed(); steps++) {
      if (this->advance_step_() != StepResult::STEP_RESULT_NEXT)
        break;
    }
  }
  bool completed() const { return this->state_ == STATE_NONE; }

 protected:
  static constexpr uint8_t STATE_NONE = 0xFF;

  enum class StepResult : uint8_t {
    STEP_RESULT_NEXT,
    // Refused; the same step is retried on the next call
    STEP_RESULT_BLOCKED,
    // Done, but end this pass to bound direct writes per loop
    STEP_RESULT_YIELD,
  };

  StepResult advance_step_();
  void next_state_() {
    this->state_++;
    this->at_ = 0;
  }

  APIConnection *client_;
  uint16_t at_{0};
  uint8_t state_{STATE_NONE};
  bool list_entities_{false};
};

}  // namespace esphome::api
#endif
