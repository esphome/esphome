#pragma once

#include <cstddef>
#include <cstdint>

namespace esphome::ble_hci_uart {

/// Splits the byte stream of a HCI H4 UART into the packets a controller sends (events and ACL data).
class H4Parser {
 public:
  static constexpr size_t MAX_PACKET = 1 + 4 + 1024;
  static constexpr uint8_t H4_ACL = 0x02;
  static constexpr uint8_t H4_EVENT = 0x04;

  /// Add one byte. Returns the packet length when it completes a packet in data(), else 0.
  size_t feed(uint8_t byte);
  /// Drop a partly received packet.
  void reset();
  /// True while a packet has started and is not complete.
  bool partial() const;
  /// The packet, valid after feed() returned its length.
  uint8_t *data();

 protected:
  uint8_t buf_[MAX_PACKET];
  size_t len_{0};
  size_t skip_{0};  // bytes left of a packet that does not fit
};

}  // namespace esphome::ble_hci_uart
