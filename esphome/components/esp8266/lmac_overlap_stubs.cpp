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

// lmac.o .bss: byte 0 is the current queue (8 or more: none), 0x28 the frame in the air, 0x30 the send queues
extern void *our_tx_eb;

void __real_lmacProcessRtsStart(uint8_t queue);
void __real_lmacProcessTXStartData(uint8_t queue);
void __real_lmacProcessCtsTimeout(uint8_t queue);
void __real_lmacProcessTxRtsError(uint8_t error, uint8_t queue);
void lmacProcessAckTimeout();

// Bench only: starts held back, ends moved to the right queue, lost ends replaced by a retry
volatile uint32_t esphome_lmac_overlap[3];

}  // extern "C"

namespace esphome::esp8266 {

static constexpr uint8_t QUEUE_COUNT = 8;
enum QueueState : uint8_t { QUEUE_STATE_ENABLED = 1, QUEUE_STATE_SENDING = 2 };

static inline __attribute__((always_inline)) uint8_t *lmac_data() {
  return reinterpret_cast<uint8_t *>(&our_tx_eb) - 0x28;
}
static inline __attribute__((always_inline)) uint8_t queue_state(uint8_t queue) {
  return lmac_data()[0x30 + queue * 36 + 17];
}
static inline __attribute__((always_inline)) void *frame_in_air() {
  return *reinterpret_cast<void *volatile *>(&our_tx_eb);
}

// The current queue when it is another one and its frame or its RTS has not ended yet, else QUEUE_COUNT
static uint8_t IRAM_ATTR __attribute__((noinline)) unfinished_queue(uint8_t queue) {
  const uint8_t current = lmac_data()[0];
  if (current >= QUEUE_COUNT || current == queue || queue >= QUEUE_COUNT)
    return QUEUE_COUNT;
  const uint8_t waiting = frame_in_air() != nullptr ? QUEUE_STATE_SENDING : QUEUE_STATE_ENABLED;
  return queue_state(current) == waiting ? current : QUEUE_COUNT;
}

// The hardware sends one frame at a time, so the older one is over and its result is gone: send it again
static void IRAM_ATTR __attribute__((noinline)) retry_unfinished(uint8_t current) {
  esphome_lmac_overlap[2] = esphome_lmac_overlap[2] + 1;
  if (frame_in_air() != nullptr) {
    lmacProcessAckTimeout();
  } else {
    __real_lmacProcessCtsTimeout(current);
  }
}

// Returns the queue whose RTS failed and makes it the current one
static uint8_t IRAM_ATTR __attribute__((noinline)) failed_rts_queue(uint8_t queue) {
  const uint8_t current = unfinished_queue(queue);
  if (current != QUEUE_COUNT) {
    if (frame_in_air() == nullptr) {
      esphome_lmac_overlap[1] = esphome_lmac_overlap[1] + 1;
      return current;
    }
    retry_unfinished(current);
  }
  if (queue < QUEUE_COUNT && queue_state(queue) == QUEUE_STATE_ENABLED)
    lmac_data()[0] = queue;
  return queue;
}

}  // namespace esphome::esp8266

extern "C" {

void IRAM_ATTR __wrap_lmacProcessRtsStart(uint8_t queue) {
  using namespace esphome::esp8266;
  if (unfinished_queue(queue) != QUEUE_COUNT) {
    // The end that follows in this interrupt belongs to the current queue
    esphome_lmac_overlap[0] = esphome_lmac_overlap[0] + 1;
    return;
  }
  __real_lmacProcessRtsStart(queue);
}

void IRAM_ATTR __wrap_lmacProcessTXStartData(uint8_t queue) {
  using namespace esphome::esp8266;
  const uint8_t current = unfinished_queue(queue);
  if (current != QUEUE_COUNT)
    retry_unfinished(current);
  __real_lmacProcessTXStartData(queue);
}

void IRAM_ATTR __wrap_lmacProcessCtsTimeout(uint8_t queue) {
  __real_lmacProcessCtsTimeout(esphome::esp8266::failed_rts_queue(queue));
}

void IRAM_ATTR __wrap_lmacProcessTxRtsError(uint8_t error, uint8_t queue) {
  __real_lmacProcessTxRtsError(error, esphome::esp8266::failed_rts_queue(queue));
}

}  // extern "C"
// NOLINTEND(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)

#endif  // USE_ESP8266
