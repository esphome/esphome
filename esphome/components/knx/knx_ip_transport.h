#pragma once

#include "esphome/core/defines.h"
#ifdef USE_NETWORK
#include <memory>

#include "esphome/components/socket/socket.h"
#include "esphome/core/helpers.h"
#include "knx_transport.h"

namespace esphome::knx {

/// KNXnet/IP routing: group telegrams as UDP datagrams on a multicast group.
class KnxIpTransport final : public KnxTransport {
 public:
  KnxIpTransport(const char *multicast_address, uint16_t port) : multicast_address_(multicast_address), port_(port) {}

  void loop(uint32_t now) override;
  bool send(const Telegram &t) override { return this->socket_ != nullptr && this->queue_.push(t); }
  bool is_ready() const override { return this->socket_ != nullptr; }
  bool can_send() const override { return this->socket_ != nullptr && this->queue_.size() < QUEUE_SIZE; }
  bool take_lost() override {
    const bool lost = this->lost_;
    this->lost_ = false;
    return lost;
  }
  void dump_config() override;

 protected:
  static constexpr size_t QUEUE_SIZE = 16;
  static constexpr uint32_t OPEN_RETRY_MS = 1000;
  // At most 50 telegrams per second; a fixed pause of 20 ms is the simple form the specification allows
  static constexpr uint32_t SEND_GAP_MS = 20;

  bool open_();
  void close_();
  void receive_(uint32_t now);
  void on_busy_(uint32_t now, uint16_t wait_ms);
  void send_next_(uint32_t now);

  std::unique_ptr<socket::UDPSocket> socket_;
  const char *multicast_address_;
  StaticRingBuffer<Telegram, QUEUE_SIZE> queue_;
  RateLimiter<OPEN_RETRY_MS> open_retry_;
  RateLimiter<SEND_GAP_MS> send_gap_;
  // Sending is paused until this time while busy_ is set
  uint32_t busy_until_{0};
  uint32_t last_busy_{0};
  // When busy_count_ next goes down by one
  uint32_t busy_decay_at_{0};
  uint16_t port_;
  // Busy frames seen lately ("N" in the routing specification); stretches the random extra pause
  uint8_t busy_count_{0};
  bool busy_{false};
  // The last receive pass stopped before the socket was empty
  bool receive_pending_{false};
  // Queued telegrams were discarded and the hub has not asked yet
  bool lost_{false};
};

}  // namespace esphome::knx
#endif  // USE_NETWORK
