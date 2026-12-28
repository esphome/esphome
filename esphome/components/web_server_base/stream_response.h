#pragma once

#include "esphome/core/defines.h"

// The long lived stream response the /events layer writes to, for the platform's web server
#ifdef USE_ESP32
#include "esphome/components/web_server_idf/web_server_idf.h"

#include <sys/socket.h>

namespace esphome::web_server_base {
using web_server_idf::AsyncStreamResponse;
// One entry of the gather list AsyncStreamResponse::write() takes
using StreamIovec = ::iovec;
}  // namespace esphome::web_server_base
#elif defined(USE_ARDUINO)
// ESP8266, RP2040 and LibreTiny: ESPAsyncWebServer, with the connection taken from the request
#include "async_stream_response.h"
#include "esphome/core/helpers.h"

namespace esphome::web_server_base {
#ifndef ESPHOME_THREAD_MULTI_ATOMICS
// Guards the hand-off of new streams from the network context to the main loop where the CPU has no atomic
// read-modify-write: the lwIP lock keeps RP2's network IRQ out, the mutex BK72xx's async_tcp task; each is a no-op
// where it is not needed (both on ESP8266)
class StreamIntakeGuard {
 public:
  explicit StreamIntakeGuard(Mutex &mutex) : guard_(mutex) {}

 protected:
  LwIPLock lock_;
  LockGuard guard_;
};
#endif
}  // namespace esphome::web_server_base
#endif
