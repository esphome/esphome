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
 * libpp.a from SDK 2.2.1, all five 2.2.x builds and 3.0.5.
 */

#include "esphome/core/defines.h"

#ifdef USE_ESP8266

#if !defined(NONOSDK221) && !defined(NONOSDK22x_190313) && !defined(NONOSDK22x_190703) && \
    !defined(NONOSDK22x_191024) && !defined(NONOSDK22x_191105) && !defined(NONOSDK22x_191122) && !defined(NONOSDK305)
#error "Check the register and the data layout in this file against libpp.a of this SDK, then add it here"
#endif

#include "esphome/core/helpers.h"

#include <Arduino.h>

// NOLINTBEGIN(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)
extern "C" {

void __real_lmacProcessAckTimeout();
void __real_lmacProcessTxSuccess(uint32_t queue, uint32_t rssi);
void __real_lmacProcessTXStartData(uint32_t queue);
void __real_lmacProcessCtsTimeout(uint32_t queue);
void __real_lmacProcessTxRtsError(uint32_t error, uint32_t queue);

}  // extern "C"

namespace esphome::esp8266 {

static constexpr uint32_t TX_QUEUE_COUNT = 8;

enum class TxQueueState : uint8_t {
  TX_QUEUE_STATE_WAITING = 1,  // for its turn, or for the answer to its RTS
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
  uint8_t library_data_before_frame[4];
  void *frame_on_air;
  uint8_t library_data_after_frame[4];
  TxQueue queues[TX_QUEUE_COUNT];
};
static_assert(offsetof(TxState, statistics) == 4);
static_assert(offsetof(TxState, frame_on_air) == 0x28);
static_assert(offsetof(TxState, queues) == 0x30);
static_assert(sizeof(TxQueue) == 36);

extern "C" {
// The library's transmit state has no public name of its own, only its second field has
extern TxState tx_state asm("lmacConfMib-4");
}

// The queue whose RTS has no result yet, TX_QUEUE_COUNT: none
static uint8_t open_rts_queue = TX_QUEUE_COUNT;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

// The queue whose data start was handled together with its end, TX_QUEUE_COUNT: none
static uint8_t early_started_queue = TX_QUEUE_COUNT;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

#ifdef CLANG_TIDY  // clang does not know the registers
static bool is_end_pending() { return true; }
static bool is_data_start_pending() { return true; }
static uint32_t get_ended_queue() { return 0; }
#else
static constexpr uint32_t INTERRUPT_DATA_START = 1 << 18;
static constexpr uint32_t INTERRUPT_TX_END = 1 << 19;
// The library's interrupt handler, which calls the wraps, keeps the interrupt status here
register uint32_t interrupt_status asm("a12");

static inline ESPHOME_ALWAYS_INLINE bool is_end_pending() { return (interrupt_status & INTERRUPT_TX_END) != 0; }
static inline ESPHOME_ALWAYS_INLINE bool is_data_start_pending() {
  return (interrupt_status & INTERRUPT_DATA_START) != 0;
}
#if defined(NONOSDK221) || defined(NONOSDK305)
static constexpr uint32_t get_ended_queue() { return TX_QUEUE_COUNT; }  // unknown: these keep no transmit status
#else
// The handler keeps the transmit status here, bits 8 to 11 are the queue whose end came last
register uint32_t transmit_status asm("a15");
static inline ESPHOME_ALWAYS_INLINE uint32_t get_ended_queue() { return (transmit_status >> 8) & 0xF; }
#endif
#endif

// Returns the older queue that must be finished first, else new_queue: the queue of the frame on air, or the one whose
// RTS the pending end belongs to. Only one frame can be on air, so without a pending end the end of that frame was
// lost.
static uint32_t IRAM_ATTR get_queue_to_finish(uint32_t new_queue) {
  if (tx_state.frame_on_air != nullptr)
    return tx_state.active_queue;
  if (is_end_pending() && open_rts_queue < TX_QUEUE_COUNT &&
      tx_state.queues[open_rts_queue].state == TxQueueState::TX_QUEUE_STATE_WAITING)
    return open_rts_queue;
  return new_queue;
}

// Called when new_queue has the result of its RTS. Returns the older queue if the result of its RTS is still open, else
// new_queue. Makes the returned queue active if it is waiting. If an older frame was on air, ends that first.
static uint32_t IRAM_ATTR activate_queue_to_finish(uint32_t new_queue) {
  uint32_t queue = new_queue;
  // The library passes a higher number to mean the active queue
  if (new_queue < TX_QUEUE_COUNT) {
    queue = get_queue_to_finish(new_queue);
    if (queue != new_queue && tx_state.frame_on_air != nullptr) {
      // The result of the older frame was overwritten by the new event or lost.
      // Handle that frame as not acknowledged, so that it is sent again.
      __real_lmacProcessAckTimeout();
      queue = new_queue;
    }
    // Also needed without a pending end: completes the switch that the RTS start put off
    if (tx_state.queues[queue].state == TxQueueState::TX_QUEUE_STATE_WAITING)
      tx_state.active_queue = queue;
  }
  // If this was the result of the older RTS, the one of new_queue is still to come
  open_rts_queue = queue == new_queue ? TX_QUEUE_COUNT : new_queue;
  return queue;
}

// Called before the end of a frame is handled. If a whole newer frame came and went before this interrupt, the end is
// that of the newer frame: ends the older one as not acknowledged and handles the start of the newer one.
static void IRAM_ATTR activate_ended_queue() {
  const uint32_t queue = get_ended_queue();
  if (tx_state.frame_on_air == nullptr || queue == tx_state.active_queue || queue >= TX_QUEUE_COUNT ||
      !is_data_start_pending() || tx_state.queues[queue].state != TxQueueState::TX_QUEUE_STATE_WAITING)
    return;
  __real_lmacProcessAckTimeout();
  __real_lmacProcessTXStartData(queue);
  early_started_queue = queue;
}

extern "C" {

// A frame was acknowledged.
void IRAM_ATTR __wrap_lmacProcessTxSuccess(uint32_t queue, uint32_t rssi) {
  activate_ended_queue();
  __real_lmacProcessTxSuccess(queue, rssi);
}

// A frame was not acknowledged.
void IRAM_ATTR __wrap_lmacProcessAckTimeout() {
  activate_ended_queue();
  __real_lmacProcessAckTimeout();
}

// An RTS was sent. The library's own version always makes new_queue active.
void IRAM_ATTR __wrap_lmacProcessRtsStart(uint32_t new_queue) {
  const uint32_t queue = get_queue_to_finish(new_queue);
  tx_state.active_queue = queue;
  // With two open, the older one gets its result first. SDK 3.0.5 reports an RTS after its data, then none is open.
  if (queue != open_rts_queue && tx_state.queues[new_queue].state == TxQueueState::TX_QUEUE_STATE_WAITING)
    open_rts_queue = new_queue;
}

// A frame is being sent. If an older queue got no answer to its RTS, handle that first.
void IRAM_ATTR __wrap_lmacProcessTXStartData(uint32_t new_queue) {
  const bool is_handled = new_queue == early_started_queue;
  early_started_queue = TX_QUEUE_COUNT;
  const uint32_t queue = is_handled ? new_queue : activate_queue_to_finish(new_queue);
  open_rts_queue = TX_QUEUE_COUNT;
  if (is_handled)
    return;
  if (queue != new_queue)
    __real_lmacProcessCtsTimeout(queue);
  __real_lmacProcessTXStartData(new_queue);
}

// An RTS got no answer.
void IRAM_ATTR __wrap_lmacProcessCtsTimeout(uint32_t new_queue) {
  __real_lmacProcessCtsTimeout(activate_queue_to_finish(new_queue));
}

// An RTS could not be sent.
void IRAM_ATTR __wrap_lmacProcessTxRtsError(uint32_t error, uint32_t new_queue) {
  __real_lmacProcessTxRtsError(error, activate_queue_to_finish(new_queue));
}

}  // extern "C"

}  // namespace esphome::esp8266
// NOLINTEND(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)

#endif  // USE_ESP8266
