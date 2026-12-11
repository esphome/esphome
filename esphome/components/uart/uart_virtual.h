#pragma once

#include "uart_component.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome::uart {

/// Takes a block of bytes in one call, so the writer's frame boundaries survive.
class UARTSink {
 public:
  virtual void on_block(const uint8_t *data, size_t len) = 0;
  /// A block of len bytes that never reached on_block(), for the sink to log with the reason.
  virtual void on_dropped(size_t len, const LogString *why) = 0;
};

/// UART without a wire: the derived class writes and feeds reads with inject_rx(). Reads never wait. Main loop only.
/// The RX_BUFFER_SIZE byte ring lives in the object; set_rx_buffer_size() does not resize it.
template<size_t RX_BUFFER_SIZE> class VirtualUARTComponent : public UARTComponent {
 public:
  VirtualUARTComponent() { this->rx_buffer_size_ = RX_BUFFER_SIZE; }

  /// Hands one whole block to the attached sink, else adds it to the RX ring. False, and nothing kept, when it does
  /// not fit; a sink logs the blocks it drops itself.
  bool inject_rx(const uint8_t *data, size_t len) {
#ifdef USE_UART_RX_SINK
    if (this->rx_sink_ != nullptr)
      return this->push_to_sink_(data, len);
#endif
    if (len > this->rx_.free_space())
      return false;
    this->rx_.push(data, len);
    return true;
  }
  /// inject_rx() for a constant payload in flash on ESP8266, read without a heap copy. With a sink attached, a block
  /// over SINK_PROGMEM_BLOCK_MAX bytes is handed to the sink as dropped: a bridge to a line takes no more in one block
  /// anyway.
  bool inject_rx_progmem(const uint8_t *data, size_t len) {
#ifdef USE_UART_RX_SINK
    if (this->rx_sink_ != nullptr) {
      uint8_t block[SINK_PROGMEM_BLOCK_MAX];
      if (len > sizeof(block)) {
        this->rx_sink_->on_dropped(len, LOG_STR("Constant over 256 bytes"));
        return true;
      }
      progmem_memcpy(block, data, len);
      return this->push_to_sink_(block, len);
    }
#endif
    if (len > this->rx_.free_space())
      return false;
    for (size_t i = 0; i < len; i++)
      this->rx_.push(progmem_read_byte(data + i));
    return true;
  }

#ifdef USE_UART_RX_SINK
  /// A reader that takes every received block as it arrives, so nothing waits in the ring.
  void set_rx_sink(UARTSink *sink) { this->rx_sink_ = sink; }
#endif

  bool peek_byte(uint8_t *data) override {
    if (this->rx_.empty())
      return false;
    *data = this->rx_.front();
    return true;
  }
  bool read_array(uint8_t *data, size_t len) override {
    if (this->rx_.size() < len)
      return false;
    this->rx_.pop(data, len);
#ifdef USE_UART_DEBUGGER
    for (size_t i = 0; i < len; i++)
      this->debug_callback_.call(UART_DIRECTION_RX, data[i]);
#endif
    return true;
  }
  size_t available() override { return this->rx_.size(); }
#if defined(USE_ESP8266) || defined(USE_ESP32) || defined(USE_ZEPHYR)
  using UARTComponent::load_settings;
  // Nothing is clocked, so there is nothing to apply.
  void load_settings(bool dump_config) override {}
#endif

 protected:
  void check_logger_conflict() override {}
  /// For write_array() of the derived class: hands the written bytes to a configured UART debugger.
  void debug_tx_(const uint8_t *data, size_t len) {
#ifdef USE_UART_DEBUGGER
    for (size_t i = 0; i < len; i++)
      this->debug_callback_.call(UART_DIRECTION_TX, data[i]);
#endif
  }

#ifdef USE_UART_RX_SINK
  // The stack copy inject_rx_progmem() hands to a sink; a longer constant is dropped.
  static constexpr size_t SINK_PROGMEM_BLOCK_MAX = 256;

  bool push_to_sink_(const uint8_t *data, size_t len) {
    // read_array() is not called on these bytes, so they are passed to the debugger here
#ifdef USE_UART_DEBUGGER
    for (size_t i = 0; i < len; i++)
      this->debug_callback_.call(UART_DIRECTION_RX, data[i]);
#endif
    this->rx_sink_->on_block(data, len);
    return true;
  }
#endif

  StaticRingBuffer<uint8_t, RX_BUFFER_SIZE> rx_;
#ifdef USE_UART_RX_SINK
  UARTSink *rx_sink_{nullptr};
#endif
};

}  // namespace esphome::uart
