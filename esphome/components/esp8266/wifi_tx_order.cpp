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
 *
 * The register and the data layout used here were checked in the disassembly of
 * libpp.a from SDK 2.2.1, all five 2.2.x builds and 3.0.5. Check them again
 * before allowing another SDK: a mismatch still builds.
 */

#include "esphome/core/defines.h"

#ifdef USE_ESP8266

#include "esphome/core/helpers.h"

#include <Arduino.h>

// NOLINTBEGIN(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)
extern "C" {

void lmacProcessAckTimeout();
void __real_lmacProcessTXStartData(uint32_t queue);
void __real_lmacProcessCtsTimeout(uint32_t queue);
void __real_lmacProcessTxRtsError(uint32_t error, uint32_t queue);

}  // extern "C"

namespace esphome::esp8266 {

static constexpr uint32_t TX_QUEUE_COUNT = 8;

enum class TxQueueState : uint8_t {
  TX_QUEUE_STATE_WAITING = 1,  // for its turn, or for the answer to its RTS
  TX_QUEUE_STATE_SENDING = 2,
};

// The library's own data. The library_data fields are not used here, they only put the others at the right place.
struct TxQueue {
  uint8_t library_data_before_state[17];
  TxQueueState state;
  uint8_t library_data_after_state[18];
};
struct TxState {
  uint8_t active_queue;    // TX_QUEUE_COUNT or higher: none
  uint32_t statistics[8];  // lmacConfMib
  void *next_burst_frame;  // the active queue may send several frames in a row
  void *frame_on_air;
  uint8_t library_data;
  alignas(4) TxQueue queues[TX_QUEUE_COUNT];
};
static_assert(offsetof(TxState, statistics) == 4);
static_assert(offsetof(TxState, frame_on_air) == 0x28);
static_assert(offsetof(TxState, queues) == 0x30);
static_assert(sizeof(TxQueue) == 36);

extern "C" {
// The library's transmit state has no public name of its own, only its second field has
extern TxState tx_state asm("lmacConfMib-4");
}

#ifdef CLANG_TIDY  // clang does not know the register
static bool is_end_pending() { return true; }
#else
static constexpr uint32_t INTERRUPT_TX_END = 1 << 19;
// The library's interrupt handler, which calls the wraps, keeps the interrupt status here
register uint32_t interrupt_status asm("a12");

static inline ESPHOME_ALWAYS_INLINE bool is_end_pending() { return (interrupt_status & INTERRUPT_TX_END) != 0; }
#endif

// Returns the active queue if the pending end (of its frame or its RTS) belongs to it, else new_queue.
static uint32_t IRAM_ATTR get_queue_to_finish(uint32_t new_queue) {
  const uint32_t active_queue = tx_state.active_queue;
  if (!is_end_pending() || active_queue >= TX_QUEUE_COUNT)
    return new_queue;
  TxQueueState unfinished_state = TxQueueState::TX_QUEUE_STATE_SENDING;
  if (tx_state.frame_on_air == nullptr) {
    // Between two frames of a burst the active queue has nothing to finish
    if (tx_state.next_burst_frame != nullptr)
      return new_queue;
    // Otherwise it can only be waiting for the answer to its RTS
    unfinished_state = TxQueueState::TX_QUEUE_STATE_WAITING;
  }
  return tx_state.queues[active_queue].state == unfinished_state ? active_queue : new_queue;
}

// The library takes every event for one of new_queue. Returns the queue it really belongs to and makes that one active.
static uint32_t IRAM_ATTR activate_queue_of_event(uint32_t new_queue) {
  // The library passes a higher number to mean the active queue
  if (new_queue >= TX_QUEUE_COUNT)
    return new_queue;
  uint32_t queue = get_queue_to_finish(new_queue);
  if (queue != new_queue && tx_state.frame_on_air != nullptr) {
    // The older queue was sending its frame, so the event is about new_queue, but it overwrote the older result.
    // Handle the older frame as not acknowledged, so that it is sent again.
    lmacProcessAckTimeout();
    queue = new_queue;
  }
  // Also needed without a pending end: completes the switch that the RTS start put off
  if (tx_state.queues[queue].state == TxQueueState::TX_QUEUE_STATE_WAITING)
    tx_state.active_queue = queue;
  return queue;
}

extern "C" {

// An RTS was sent. The library's own version always makes new_queue active.
void IRAM_ATTR __wrap_lmacProcessRtsStart(uint32_t new_queue) {
  tx_state.active_queue = get_queue_to_finish(new_queue);
}

// A frame is being sent. If an older queue got no answer to its RTS, handle that first.
void IRAM_ATTR __wrap_lmacProcessTXStartData(uint32_t new_queue) {
  const uint32_t queue = activate_queue_of_event(new_queue);
  if (queue != new_queue)
    __real_lmacProcessCtsTimeout(queue);
  __real_lmacProcessTXStartData(new_queue);
}

// An RTS got no answer.
void IRAM_ATTR __wrap_lmacProcessCtsTimeout(uint32_t new_queue) {
  __real_lmacProcessCtsTimeout(activate_queue_of_event(new_queue));
}

// An RTS could not be sent.
void IRAM_ATTR __wrap_lmacProcessTxRtsError(uint32_t error, uint32_t new_queue) {
  __real_lmacProcessTxRtsError(error, activate_queue_of_event(new_queue));
}

}  // extern "C"

}  // namespace esphome::esp8266
// NOLINTEND(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)

#endif  // USE_ESP8266
