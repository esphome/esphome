#pragma once

#include <span>

#include "esphome/core/helpers.h"
#include "knx_protocol.h"

namespace esphome::knx {

/// A medium that carries group telegrams. It owns the send queue, because how fast and how reliably
/// telegrams go out depends on the medium.
class KnxTransport {
 public:
  using TelegramCallback = InstanceCallback<void(const Telegram &)>;

  virtual void setup() {}
  virtual void loop(uint32_t now) = 0;
  /// Queue a telegram. Returns false when the transport is not ready or the queue is full.
  virtual bool send(const Telegram &t) = 0;
  /// True once telegrams can be sent and received.
  virtual bool is_ready() const = 0;
  /// True when send() would accept a telegram now.
  virtual bool can_send() const = 0;
  /// True once after telegrams that send() had accepted were discarded.
  virtual bool take_lost() = 0;
  /// The group addresses this node uses, sorted. A twisted pair transport must acknowledge telegrams
  /// sent to them; an IP transport has no use for the list.
  virtual void set_group_filter(std::span<const uint16_t> addresses) {}
  virtual void dump_config() {}

  void set_on_telegram(TelegramCallback callback) { this->on_telegram_ = callback; }

 protected:
  // Transports live for the whole run and are never deleted through this class
  ~KnxTransport() = default;

  TelegramCallback on_telegram_{};
};

}  // namespace esphome::knx
