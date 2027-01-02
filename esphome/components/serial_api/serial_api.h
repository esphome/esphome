#pragma once

#include "esphome/components/socket/tcp_client_link.h"
#include "esphome/components/uart/uart.h"
#include "esphome/components/uart/uart_virtual.h"
#include "esphome/core/component.h"

#include <cstdint>

namespace esphome::serial_api {

// Frame, both directions: magic "ESPAPI" (6) | type (1) | argument (1) | payload length (2, little endian) |
// payload | CRC-16/MODBUS of everything after the magic (2, little endian). Only DATA frames carry a payload.
inline constexpr size_t MAGIC_SIZE = 6;
inline constexpr size_t HEADER_SIZE = MAGIC_SIZE + 4;
inline constexpr size_t CRC_SIZE = 2;
inline constexpr size_t MAX_PAYLOAD = 1024;
inline constexpr uint8_t PROTOCOL_VERSION = 1;

enum class FrameType : uint8_t {
  FRAME_TYPE_OPEN = 1,   // argument: protocol version of the sender; the device answers with its own
  FRAME_TYPE_DATA = 2,   // argument: counts up from 0 after each OPEN, per direction
  FRAME_TYPE_CLOSE = 3,  // argument: a CloseReason
};

enum class CloseReason : uint8_t {
  CLOSE_REASON_ENDED = 0,        // The other end closed the session
  CLOSE_REASON_UNAVAILABLE = 1,  // The API server did not accept the connection
  CLOSE_REASON_BAD_FRAME = 2,    // A frame was damaged, cut short or out of order
  CLOSE_REASON_NO_SESSION = 3,   // DATA arrived while no session was open
};

/// The UART another reader, such as improv_serial, uses for the bytes on the port that are not part of a frame.
class SerialAPIPassthrough final : public uart::VirtualUARTComponent<300> {
 public:
  explicit SerialAPIPassthrough(uart::UARTComponent *port) : port_(port) {}
  void write_array(const uint8_t *data, size_t len) override {
    this->debug_bytes_(uart::UART_DIRECTION_TX, data, len);
    this->port_->write_array(data, len);
  }
  uart::UARTFlushResult flush() override { return this->port_->flush(); }

 protected:
  uart::UARTComponent *port_;
};

/// Carries one native API connection over a serial port, as frames, to the API server's own TCP port.
class SerialAPI final : public Component, public uart::UARTDevice {
 public:
  void set_passthrough(SerialAPIPassthrough *passthrough) { this->passthrough_ = passthrough; }

  void setup() override;
  void loop() override;
  void dump_config() override;
  void on_shutdown() override;
  float get_setup_priority() const override { return setup_priority::AFTER_WIFI; }

 protected:
  enum class SessionState : uint8_t {
    SESSION_STATE_IDLE,
    SESSION_STATE_CONNECTING,
    SESSION_STATE_OPEN,
  };

  void read_port_();
  void on_header_byte_(uint8_t byte);
  void on_frame_();
  void bad_frame_();
  void forward_(const uint8_t *data, size_t len);
  void read_link_();
  void send_frame_(FrameType type, uint8_t argument, uint8_t *frame, size_t len);
  void send_control_(FrameType type, uint8_t argument);
  void open_();
  void close_(CloseReason reason, bool notify);

  static_assert(MAX_PAYLOAD <= socket::TcpClientLinkBase::TX_BUFFER_SIZE, "a payload must fit the link's buffer");
  // Its outgoing buffer also holds the payload of the frame being received, until the CRC is checked
  socket::TcpClientLink link_;
  SerialAPIPassthrough *passthrough_{nullptr};
  uint32_t last_rx_ms_{0};
  // Bytes of the current frame read so far, the header included
  uint16_t pos_{0};
  uint16_t payload_len_{0};
  uint8_t header_[HEADER_SIZE];
  uint8_t crc_[CRC_SIZE];
  uint8_t rx_sequence_{0};
  uint8_t tx_sequence_{0};
  SessionState state_{SessionState::SESSION_STATE_IDLE};
  // A read from the link stopped before it was empty; its ready() stays false until new data arrives
  bool link_rx_pending_{false};
};

}  // namespace esphome::serial_api
