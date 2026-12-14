#pragma once

#include "uart_component.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome::uart {

/// Takes a block of bytes in one call, so the writer's frame boundaries survive.
class UARTSink {
 public:
  /// The longest block a bridge sends in one piece, and the longest constant inject_rx_progmem() hands to a sink.
  static constexpr size_t BLOCK_SIZE = 256;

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
    if (this->rx_sink_ != nullptr) {
      this->push_to_sink_(data, len);
      return true;
    }
#endif
    if (len > this->rx_.free_space())
      return false;
    this->rx_.push(data, len);
    return true;
  }
  /// inject_rx() for a constant payload in flash on ESP8266, read without a heap copy. With a sink attached, a block
  /// over UARTSink::BLOCK_SIZE bytes is handed to the sink as dropped: a bridge to a line takes no more in one block
  /// anyway.
  bool inject_rx_progmem(const uint8_t *data, size_t len) {
#ifdef USE_UART_RX_SINK
    if (this->rx_sink_ != nullptr) {
      if (len > UARTSink::BLOCK_SIZE) {
        this->rx_sink_->on_dropped(len, LOG_STR("Constant longer than a block"));
        return true;
      }
#ifdef USE_ESP8266
      // The sink reads RAM: copy the constant out of flash.
      uint8_t block[UARTSink::BLOCK_SIZE];
      progmem_memcpy(block, data, len);
      data = block;
#endif
      this->push_to_sink_(data, len);
      return true;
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
    this->debug_bytes_(UART_DIRECTION_RX, data, len);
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
  /// Hands the bytes to a configured UART debugger; write_array() of the derived class passes UART_DIRECTION_TX.
  void debug_bytes_(UARTDirection direction, const uint8_t *data, size_t len) {
#ifdef USE_UART_DEBUGGER
    for (size_t i = 0; i < len; i++)
      this->debug_callback_.call(direction, data[i]);
#endif
  }

#ifdef USE_UART_RX_SINK
  void push_to_sink_(const uint8_t *data, size_t len) {
    // read_array() is not called on these bytes, so they are passed to the debugger here
    this->debug_bytes_(UART_DIRECTION_RX, data, len);
    this->rx_sink_->on_block(data, len);
  }
#endif

  StaticRingBuffer<uint8_t, RX_BUFFER_SIZE> rx_;
#ifdef USE_UART_RX_SINK
  UARTSink *rx_sink_{nullptr};
#endif
};

}  // namespace esphome::uart
