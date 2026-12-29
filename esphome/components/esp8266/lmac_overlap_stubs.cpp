/*
 * Linker wraps for the SDK's Wi-Fi send interrupt.
 *
 * wDev_ProcessFiq() handles the start of a new frame before the end of the
 * previous one. When the interrupt is late and both are pending, the SDK books
 * the end on the wrong send queue: that queue then stops until a reboot, or the
 * SDK hangs in one of its endless loops. The wraps put the two back in order.
 * They keep no state of their own.
 */

#include "esphome/core/defines.h"

#ifdef USE_ESP8266

#include <Arduino.h>

// NOLINTBEGIN(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)
extern "C" {

// Second member of the SDK's send state in lmac.o .bss
extern uint32_t lmacConfMib[];

void __real_lmacProcessTXStartData(uint32_t queue);
void __real_lmacProcessCtsTimeout(uint32_t queue);
void __real_lmacProcessTxRtsError(uint32_t error, uint32_t queue);
void lmacProcessAckTimeout();

}  // extern "C"

namespace esphome::esp8266 {

static constexpr uint32_t NO_QUEUE = 8;

struct SendQueue {
  uint8_t data[17];
  uint8_t state;  // 1: enabled or RTS sent, 2: sending
  uint8_t more[18];
};
struct SendState {
  uint8_t current;  // 8 or more: none
  uint8_t data[39];
  void *frame;  // in the air
  uint32_t wait_frame;
  SendQueue queues[NO_QUEUE];
};
static_assert(sizeof(SendQueue) == 36 && offsetof(SendState, frame) == 0x28 && offsetof(SendState, queues) == 0x30);

static inline __attribute__((always_inline)) SendState *send_state() {
  return reinterpret_cast<SendState *>(lmacConfMib - 1);
}

// The current queue is another one and its frame or its RTS has not ended yet
static bool IRAM_ATTR __attribute__((noinline)) has_unfinished_queue(uint32_t queue) {
  const SendState *state = send_state();
  const uint32_t current = state->current;
  return current != queue && current < NO_QUEUE && state->queues[current].state == (state->frame != nullptr ? 2 : 1);
}

// Returns the queue whose RTS failed: an unfinished one before the given one, which else becomes the current queue.
// The hardware sends one frame at a time, so an unfinished frame is over and its result is gone: it is sent again.
static uint32_t IRAM_ATTR __attribute__((noinline)) failed_rts_queue(uint32_t queue) {
  SendState *state = send_state();
  if (queue >= NO_QUEUE)
    return queue;
  if (has_unfinished_queue(queue)) {
    if (state->frame == nullptr)
      return state->current;
    lmacProcessAckTimeout();
  }
  if (state->queues[queue].state == 1)
    state->current = queue;
  return queue;
}

}  // namespace esphome::esp8266

extern "C" {

// The SDK function only does the assignment. When it is skipped, the end that follows is for the current queue.
void IRAM_ATTR __wrap_lmacProcessRtsStart(uint32_t queue) {
  using namespace esphome::esp8266;
  if (!has_unfinished_queue(queue))
    send_state()->current = queue;
}

void IRAM_ATTR __wrap_lmacProcessTXStartData(uint32_t queue) {
  const uint32_t failed = esphome::esp8266::failed_rts_queue(queue);
  if (failed != queue)
    __real_lmacProcessCtsTimeout(failed);
  __real_lmacProcessTXStartData(queue);
}

void IRAM_ATTR __wrap_lmacProcessCtsTimeout(uint32_t queue) {
  __real_lmacProcessCtsTimeout(esphome::esp8266::failed_rts_queue(queue));
}

void IRAM_ATTR __wrap_lmacProcessTxRtsError(uint32_t error, uint32_t queue) {
  __real_lmacProcessTxRtsError(error, esphome::esp8266::failed_rts_queue(queue));
}

}  // extern "C"
// NOLINTEND(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)

#endif  // USE_ESP8266
