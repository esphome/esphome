#pragma once

#include "esphome/core/defines.h"
#if defined(USE_WEBSERVER) && (defined(USE_ESP32) || defined(USE_ARDUINO))

#include <cstdint>

namespace esphome::web_server {

// The /events session the iterator lists entities to
class AsyncEventSourceResponse;

/// Sends the full state of every entity to one /events session, one entity per step, from one table.
class ListEntitiesIterator final {
 public:
  explicit ListEntitiesIterator(AsyncEventSourceResponse *session) : session_(session) {}

  void begin(bool include_internal);
  /// Send the next entity, if any; a type change or a skipped internal entity takes a step too.
  void advance();
  bool completed() const { return this->state_ == STATE_NONE; }

 protected:
  static constexpr uint8_t STATE_NONE = 0xFF;

  AsyncEventSourceResponse *session_;
  uint16_t at_{0};
  uint8_t state_{STATE_NONE};
  bool include_internal_{false};
};

}  // namespace esphome::web_server
#endif
