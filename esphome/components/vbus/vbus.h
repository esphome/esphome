#pragma once

#include "esphome/core/component.h"
#include "esphome/components/uart/uart.h"
#include "esphome/core/helpers.h"

#include <cstddef>
#include <vector>

namespace esphome::vbus {

class VBus;

class VBusListener {
 public:
  // Called from the hub's dump_config(); not dump_config() so Component children don't print twice
  virtual void dump_child_config() {}
  void set_command(uint16_t command) { this->command_ = command; }
  void set_source(uint16_t source) { this->source_ = source; }
  void set_dest(uint16_t dest) { this->dest_ = dest; }

  void on_message(uint16_t command, uint16_t source, uint16_t dest, const std::vector<uint8_t> &message);

 protected:
  static constexpr uint32_t SHORT_PAYLOAD_LOG_INTERVAL_MS = 60000;

  RateLimiter<SHORT_PAYLOAD_LOG_INTERVAL_MS> short_payload_log_;
  uint16_t command_{0xffff};
  uint16_t source_{0xffff};
  uint16_t dest_{0xffff};

  bool check_payload_size_(size_t actual, size_t expected);
  // Logs the source, destination and command filter; 0xffff means any.
  void dump_filter_();
  virtual void handle_message(const std::vector<uint8_t> &message) = 0;
};

class VBus final : public uart::UARTDevice, public Component {
 public:
  void dump_config() override;
  void loop() override;

  void register_listener(VBusListener *listener) { this->listeners_.push_back(listener); }
#ifdef USE_VBUS_DATAGRAM
  template<typename F> void add_on_datagram_callback(F &&callback) {
    this->datagram_callback_.add(std::forward<F>(callback));
  }
#endif

 protected:
  // A telegram is <sync 0xaa> <9 or 15 byte header> [<6 byte frame> ...]; every other byte is 7-bit,
  // so a byte with bit 7 set that is not the sync byte always aborts the telegram in progress.
  enum class ParseState : uint8_t { PARSE_STATE_IDLE, PARSE_STATE_HEADER, PARSE_STATE_FRAMES };

  uint32_t last_rx_ms_{0};
  std::vector<uint8_t> buffer_;
  std::vector<VBusListener *> listeners_{};
#ifdef USE_VBUS_DATAGRAM
  CallbackManager<void(uint16_t, uint16_t, uint16_t, uint16_t, uint32_t)> datagram_callback_;
#endif
  uint16_t source_{0};
  uint16_t dest_{0};
  uint16_t command_{0};
  ParseState state_{ParseState::PARSE_STATE_IDLE};
  uint8_t protocol_{0};
  uint8_t frames_{0};
  uint8_t cframe_{0};
  uint8_t fbcount_{0};
  uint8_t fbytes_[6]{};
};

}  // namespace esphome::vbus
