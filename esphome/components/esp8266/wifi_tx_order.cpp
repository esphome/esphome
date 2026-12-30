/*
 * Fix for the transmit interrupt of the closed Wi-Fi library.
 *
 * The library has several transmit queues but sends one frame at a time. It
 * remembers which queue is sending: the active queue. Before some frames it
 * sends a short request (RTS) and waits for the answer (CTS).
 *
 * When the interrupt is late, the end of one frame and the start of the next
 * arrive together. The library handles the start first, so the new queue
 * becomes active and is given the end of the older frame. After that the older
 * queue never sends again, or the library stops in an endless loop until the
 * watchdog resets the board.
 *
 * These linker wraps keep the older queue active until its end is handled.
 */

#include "esphome/core/defines.h"

#ifdef USE_ESP8266

#include <Arduino.h>

// NOLINTBEGIN(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)
extern "C" {

// Part of the library's transmit state, see TxState
extern uint32_t lmacConfMib[];

void lmacProcessAckTimeout();
void __real_lmacProcessTXStartData(uint32_t queue);
void __real_lmacProcessCtsTimeout(uint32_t queue);
void __real_lmacProcessTxRtsError(uint32_t error, uint32_t queue);

}  // extern "C"

namespace esphome::esp8266 {

// Higher queue numbers mean "none" in active_queue, and "the active queue" as an argument
static constexpr uint32_t TX_QUEUE_COUNT = 8;

enum class TxQueueState : uint8_t {
  TX_QUEUE_STATE_WAITING = 1,  // for its turn, or for the answer to its RTS
  TX_QUEUE_STATE_SENDING = 2,
};

// The library's own data, the same in every version that a build can use. Only the queue states, the active queue and
// the frame on air are used here; the other fields put them at the right place.
struct TxQueue {
  uint8_t library_data_before_state[17];
  TxQueueState state;
  uint8_t library_data_after_state[18];
};
struct TxState {
  uint8_t active_queue;
  uint32_t statistics[8];  // lmacConfMib, the only part with a public name
  void *waiting_frame;
  void *frame_on_air;
  uint8_t clear_type;
  alignas(4) TxQueue queues[TX_QUEUE_COUNT];
};
static_assert(offsetof(TxState, statistics) == 4);
static_assert(offsetof(TxState, frame_on_air) == 0x28);
static_assert(offsetof(TxState, queues) == 0x30);
static_assert(sizeof(TxQueue) == 36);

static inline __attribute__((always_inline)) TxState *tx_state() {
  return reinterpret_cast<TxState *>(lmacConfMib - 1);
}

#ifndef CLANG_TIDY  // clang does not know this register
// The library's interrupt handler, which calls the wraps, keeps the interrupt status here
register uint32_t interrupt_status asm("a12");
#endif

static inline __attribute__((always_inline)) bool is_frame_end_pending() {
#ifdef CLANG_TIDY
  return true;
#else
  return (interrupt_status & (1 << 19)) != 0;
#endif
}

// Returns the active queue if the pending frame end belongs to it, else new_queue.
static inline __attribute__((always_inline)) uint32_t get_queue_to_finish(uint32_t new_queue) {
  const TxState *tx = tx_state();
  const uint32_t active_queue = tx->active_queue;
  if (!is_frame_end_pending() || active_queue >= TX_QUEUE_COUNT)
    return new_queue;
  const TxQueueState unfinished_state =
      tx->frame_on_air != nullptr ? TxQueueState::TX_QUEUE_STATE_SENDING : TxQueueState::TX_QUEUE_STATE_WAITING;
  return tx->queues[active_queue].state == unfinished_state ? active_queue : new_queue;
}

// The library blames new_queue for a failed RTS. Returns the queue it really belongs to and makes that one active.
static uint32_t IRAM_ATTR __attribute__((noinline)) activate_failed_rts_queue(uint32_t new_queue) {
  if (new_queue >= TX_QUEUE_COUNT)
    return new_queue;
  TxState *tx = tx_state();
  uint32_t failed_queue = get_queue_to_finish(new_queue);
  if (failed_queue != new_queue && tx->frame_on_air != nullptr) {
    // The older queue was past its RTS, so new_queue did fail, and that overwrote the result of the older frame.
    // Handle the older frame as not acknowledged, so that it is sent again.
    lmacProcessAckTimeout();
    failed_queue = new_queue;
  }
  if (tx->queues[failed_queue].state == TxQueueState::TX_QUEUE_STATE_WAITING)
    tx->active_queue = failed_queue;
  return failed_queue;
}

}  // namespace esphome::esp8266

extern "C" {

// An RTS was sent. The library's own version always makes new_queue active.
void IRAM_ATTR __wrap_lmacProcessRtsStart(uint32_t new_queue) {
  esphome::esp8266::tx_state()->active_queue = esphome::esp8266::get_queue_to_finish(new_queue);
}

// A frame is being sent. If an older queue got no answer to its RTS, handle that first.
void IRAM_ATTR __wrap_lmacProcessTXStartData(uint32_t new_queue) {
  const uint32_t failed_queue = esphome::esp8266::activate_failed_rts_queue(new_queue);
  if (failed_queue != new_queue)
    __real_lmacProcessCtsTimeout(failed_queue);
  __real_lmacProcessTXStartData(new_queue);
}

// An RTS got no answer.
void IRAM_ATTR __wrap_lmacProcessCtsTimeout(uint32_t new_queue) {
  __real_lmacProcessCtsTimeout(esphome::esp8266::activate_failed_rts_queue(new_queue));
}

// An RTS could not be sent.
void IRAM_ATTR __wrap_lmacProcessTxRtsError(uint32_t error, uint32_t new_queue) {
  __real_lmacProcessTxRtsError(error, esphome::esp8266::activate_failed_rts_queue(new_queue));
}

}  // extern "C"
// NOLINTEND(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)

#endif  // USE_ESP8266
