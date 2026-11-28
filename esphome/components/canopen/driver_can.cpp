// CANopenNode driver functions (301/CO_driver.h) on top of ESPHome canbus. CANptr is the CANopenComponent.
// Everything runs on the main loop: frames are received by CANopenComponent::on_frame_() (the canbus callback),
// handed to CANopenNode's receive buffers and the frame listeners by receive_(), and sent by transmit(). Frames between
// local nodes go through each receiver's queue (queue_local_(), deliver_local_()).
#include "canopen.h"

#include <array>
#include <cstring>

#include "esphome/core/application.h"
#include "esphome/core/log.h"

namespace esphome::canopen {

ESPHOME_LOG_TAG(TAG, "canopen");

void discard_pending_tx(CO_CANmodule_t *mod, CO_CANtx_t *buf) {
  if (buf->bufferFull) {
    buf->bufferFull = false;
    mod->CANtxCount--;
  }
}

static bool transmit_buffer(CO_CANmodule_t *mod, CO_CANtx_t *buf) {
  return static_cast<CANopenComponent *>(mod->CANptr)->transmit(buf->ident, buf->data, buf->DLC);
}

void CANopenComponent::on_frame_(const canbus::CanFrame &frame) {
  // CANopen uses classic CAN with 11-bit ids
#ifdef USE_CANBUS_FD
  if (frame.fd)
    return;
#endif
  const uint8_t len = frame.payload_length();
  if (frame.use_extended_id || len > 8)
    return;
  const uint16_t ident = (frame.can_id & 0x7FF) | (frame.remote_transmission_request ? 0x800 : 0);
#ifdef USE_CANOPEN_LOCAL_NODES
  if (this->bus_frame_staged_) {
    // an earlier local node queued this frame for us, behind the older local frames and ahead of its replies
    this->bus_frame_staged_ = false;
    this->deliver_local_();
    return;
  }
  // queued for the other local nodes before we send anything: what we send while handling our older local frames or
  // this one is on the bus after it
  for (CANopenComponent *node = this->next_local_; node != nullptr && node != this; node = node->next_local_)
    node->stage_bus_frame_(ident, frame.data, len);
  // frames other local nodes sent before are older: they go first
  this->deliver_local_();
#endif
  this->handle_frame_(ident, frame.data, len);
}

#ifdef USE_CANOPEN_LOCAL_NODES
void CANopenComponent::stage_bus_frame_(uint16_t ident, const uint8_t *data, uint8_t len) {
  if (this->local_queue_.capacity() == 0 || this->is_failed())
    return;  // not set up: no canbus callback either
  // set even when the queue is full and the frame is lost: otherwise this node would take itself for the first one
  this->bus_frame_staged_ = true;
  this->queue_local_(ident, data, len);
}
#endif

void CANopenComponent::handle_frame_(uint16_t ident, const uint8_t *data, uint8_t len) {
  const bool taken = this->receive_(ident, data, len);
  this->hold_flush_ = true;
#ifdef USE_CANOPEN_SDO_CLIENT
  // A reply for the running request is handled right away; CANopenNode restarts its response timer for it (and may
  // send the next segment), so the time loop() charges starts again here.
  if (CO_FLAG_READ(this->co_->SDOclient->CANrxNew)) {
    this->process_sdo_(0);
    this->sdo_last_ms_ = App.get_loop_component_start_time();
  }
#endif
  // A node processes every frame a CANopenNode object took before the next one: it keeps one received frame per
  // object (e.g. an RPDO), so a later frame of a burst would overwrite it.
  if (taken && !this->is_client_only())
    this->process_node_();
  this->hold_flush_ = false;
}

bool CANopenComponent::receive_(uint16_t ident, const uint8_t *data, uint8_t len) {
  if (this->co_ == nullptr || this->is_failed())
    return false;
  CO_CANmodule_t *mod = this->co_->CANmodule;
  CO_CANrxMsg_t msg{};
  bool taken = false;
  msg.ident = ident;
  msg.DLC = len;
  if (len != 0)  // an empty frame (SYNC) may come with a null data pointer
    memcpy(msg.data, data, len);
  for (uint16_t i = 0; i < mod->rxSize; i++) {
    CO_CANrx_t *rx = &mod->rxArray[i];
    if (rx->CANrx_callback == nullptr || ((msg.ident ^ rx->ident) & rx->mask) != 0)
      continue;
#ifdef USE_CANOPEN_SDO_CLIENT
    if (rx->object == this->co_->SDOclient && this->sdo_reply_is_stale_(data, len))
      continue;
#endif
    rx->CANrx_callback(rx->object, &msg);
    taken = true;
  }
  this->dispatch_frame_(msg);
  return taken;
}

bool CANopenComponent::transmit(uint16_t ident, const uint8_t *data, uint8_t len) {
#ifdef USE_CANOPEN_LOCAL_NODES
  // the caller's buffer may change while send_data() runs (a log handler sending a frame from it): the local nodes get
  // the bytes the bus got
  std::array<uint8_t, 8> payload{};
  if (len != 0)
    memcpy(payload.data(), data, len);
  if (this->canbus_->send_data(ident & 0x7FF, false, ident & 0x800, payload.data(), len) != canbus::ERROR_OK)
    return false;
  for (CANopenComponent *node = this->next_local_; node != nullptr && node != this; node = node->next_local_)
    node->queue_local_(ident, payload.data(), len);
  return true;
#else
  return this->canbus_->send_data(ident & 0x7FF, false, ident & 0x800, data, len) == canbus::ERROR_OK;
#endif
}

#ifdef USE_CANOPEN_LOCAL_NODES

// Called from another node's transmit(), maybe inside its processing or a log handler: only queues, doesn't log.
void CANopenComponent::queue_local_(uint16_t ident, const uint8_t *data, uint8_t len) {
  if (this->local_queue_.capacity() == 0 || this->is_failed())
    return;  // not set up
  LocalFrame f{ident, len, {}};
  if (len != 0)
    memcpy(f.data.data(), data, len);
  if (!this->local_queue_.push(f)) {
    this->local_dropped_++;
    return;
  }
  // enable_loop() may log (and is meant for a component's own context): only set the flag, the next pass enables it
  this->enable_loop_soon_any_context();
}

void CANopenComponent::deliver_local_() {
  // only the frames queued before this pass: what handling them makes this node send goes to the others' queues
  for (auto n = this->local_queue_.size(); n > 0; n--) {
    const LocalFrame f = this->local_queue_.front();
    this->local_queue_.pop();
    this->handle_frame_(f.ident, f.data.data(), f.len);
  }
  if (this->local_dropped_ != 0) {
    ESP_LOGW(TAG, "%u received frames lost (queue of %u full)", (unsigned) this->local_dropped_,
             (unsigned) LOCAL_QUEUE_SIZE);
    this->local_dropped_ = 0;
  }
}
#endif  // USE_CANOPEN_LOCAL_NODES

}  // namespace esphome::canopen

using esphome::canopen::discard_pending_tx;
using esphome::canopen::transmit_buffer;

extern "C" {

// names and signatures fixed by CO_driver.h
// NOLINTBEGIN(readability-identifier-naming,readability-non-const-parameter)

void CO_CANsetConfigurationMode(void *CANptr) {}

void CO_CANsetNormalMode(CO_CANmodule_t *CANmodule) { CANmodule->CANnormal = true; }

CO_ReturnError_t CO_CANmodule_init(CO_CANmodule_t *CANmodule, void *CANptr, CO_CANrx_t rxArray[], uint16_t rxSize,
                                   CO_CANtx_t txArray[], uint16_t txSize, uint16_t CANbitRate) {
  CANmodule->CANptr = CANptr;
  CANmodule->rxArray = rxArray;
  CANmodule->rxSize = rxSize;
  CANmodule->txArray = txArray;
  CANmodule->txSize = txSize;
  CANmodule->CANerrorStatus = 0;
  CANmodule->CANnormal = false;
  CANmodule->useCANrxFilters = false;
  CANmodule->bufferInhibitFlag = false;
  CANmodule->firstCANtxMessage = true;
  CANmodule->CANtxCount = 0;
  CANmodule->errOld = 0;
  memset(rxArray, 0, sizeof(CO_CANrx_t) * rxSize);
  memset(txArray, 0, sizeof(CO_CANtx_t) * txSize);
  return CO_ERROR_NO;
}

void CO_CANmodule_disable(CO_CANmodule_t *CANmodule) {
  if (CANmodule != nullptr)
    CANmodule->CANnormal = false;
}

CO_ReturnError_t CO_CANrxBufferInit(CO_CANmodule_t *CANmodule, uint16_t index, uint16_t ident, uint16_t mask,
                                    bool_t rtr, void *object, void (*CANrx_callback)(void *object, void *message)) {
  if (index >= CANmodule->rxSize)
    return CO_ERROR_ILLEGAL_ARGUMENT;
  CO_CANrx_t *rx = &CANmodule->rxArray[index];
  rx->object = object;
  rx->CANrx_callback = CANrx_callback;
  rx->ident = (ident & 0x7FF) | (rtr ? 0x800 : 0);
  rx->mask = (mask & 0x7FF) | 0x800;
  return CO_ERROR_NO;
}

CO_CANtx_t *CO_CANtxBufferInit(CO_CANmodule_t *CANmodule, uint16_t index, uint16_t ident, bool_t rtr, uint8_t noOfBytes,
                               bool_t syncFlag) {
  if (index >= CANmodule->txSize)
    return nullptr;
  CO_CANtx_t *tx = &CANmodule->txArray[index];
  // the SDO client sets its buffer up again for every request
  discard_pending_tx(CANmodule, tx);
  tx->ident = (ident & 0x7FF) | (rtr ? 0x800 : 0);
  tx->DLC = noOfBytes;
  tx->syncFlag = syncFlag;
  return tx;
}

CO_ReturnError_t CO_CANsend(CO_CANmodule_t *CANmodule, CO_CANtx_t *buffer) {
  if (buffer->bufferFull) {
    if (!CANmodule->firstCANtxMessage)
      CANmodule->CANerrorStatus |= CO_CAN_ERRTX_OVERFLOW;
    return CO_ERROR_TX_OVERFLOW;
  }
  if (CANmodule->CANtxCount == 0 && transmit_buffer(CANmodule, buffer)) {
    CANmodule->firstCANtxMessage = false;
    return CO_ERROR_NO;
  }
  // queued behind the others; CO_CANmodule_process() resends it from loop(). Counted once: a send re-entered from a log
  // handler inside transmit_buffer() may have queued this buffer already.
  if (!buffer->bufferFull) {
    buffer->bufferFull = true;
    CANmodule->CANtxCount++;
  }
  static_cast<esphome::canopen::CANopenComponent *>(CANmodule->CANptr)->enable_loop();
  return CO_ERROR_NO;
}

void CO_CANclearPendingSyncPDOs(CO_CANmodule_t *CANmodule) {
  for (uint16_t i = 0; i < CANmodule->txSize; i++) {
    CO_CANtx_t *tx = &CANmodule->txArray[i];
    if (tx->bufferFull && tx->syncFlag) {
      discard_pending_tx(CANmodule, tx);
      CANmodule->CANerrorStatus |= CO_CAN_ERRTX_PDO_LATE;
    }
  }
}

void CO_CANmodule_process(CO_CANmodule_t *CANmodule) {
  // also called by CO_process(); on a received frame the queue waits for loop()
  if (static_cast<esphome::canopen::CANopenComponent *>(CANmodule->CANptr)->flush_held())
    return;
  for (uint16_t i = 0; i < CANmodule->txSize && CANmodule->CANtxCount > 0; i++) {
    CO_CANtx_t *tx = &CANmodule->txArray[i];
    if (!tx->bufferFull)
      continue;
    if (!transmit_buffer(CANmodule, tx))
      break;
    // a log handler inside the send may have dropped this buffer already (discard_pending_tx(): an NMT state change
    // discarding the queued TPDOs, an SDO abort given up), so it is counted out only once
    if (tx->bufferFull) {
      tx->bufferFull = false;
      CANmodule->CANtxCount--;
    }
    CANmodule->firstCANtxMessage = false;
  }
}

// NOLINTEND(readability-identifier-naming,readability-non-const-parameter)

}  // extern "C"
