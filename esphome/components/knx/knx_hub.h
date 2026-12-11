#pragma once

#include <span>

#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/core/helpers.h"
#include "knx_protocol.h"
#include "knx_transport.h"

namespace esphome::knx {

/// Connects entities and automations to a transport. Knows group addresses, not frames or media.
class KnxHub final : public Component {
 public:
  KnxHub(KnxTransport *transport, uint16_t individual_address)
      : transport_(transport), individual_address_(individual_address) {}

  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::AFTER_CONNECTION; }

  /// Group addresses this node uses besides those of its listeners.
  void set_listen_group_addresses(const uint16_t *addresses, size_t count) {
    this->listen_addresses_ = {addresses, count};
  }

  /// Call `listener->on_telegram(const Telegram &)` for every telegram sent to group_address. With
  /// read_on_boot, one read request is sent each time the transport comes up.
  template<typename T, size_t N = KNX_LISTENER_COUNT>
    requires(N > 0)
  void register_listener(uint16_t group_address, T *listener, bool read_on_boot = false) {
    this->listeners_.push_back(
        {{listener, [](void *self, const Telegram &t) { static_cast<T *>(self)->on_telegram(t); }},
         group_address,
         read_on_boot});
  }

  /// Call `target->announce()` each time the transport comes up. It returns false when the send queue
  /// was full, and is then called again.
  template<typename T, size_t N = KNX_ANNOUNCER_COUNT>
    requires(N > 0)
  void register_announcer(T *target) {
    this->announcers_.push_back({target, [](void *self) { return static_cast<T *>(self)->announce(); }});
  }

  /// Call `target->resend()` every interval_ms.
  template<typename T> void resend_every(uint32_t interval_ms, T *target) {
    this->set_interval(interval_ms, [target]() { target->resend(); });
  }

  template<typename F> void add_on_telegram_callback(F &&callback) {
    this->telegram_callback_.add(std::forward<F>(callback));
  }

  // All return false when the value cannot be encoded, the transport is not ready or its queue is full.
  bool group_write(uint16_t group_address, Dpt dpt, float value) {
    return this->send_value_(group_address, Service::SERVICE_WRITE, dpt, value);
  }
  bool group_write_raw(uint16_t group_address, const uint8_t *data, size_t len, bool small_payload = false) {
    return this->send_raw_(group_address, Service::SERVICE_WRITE, data, len, small_payload);
  }
  bool group_response(uint16_t group_address, Dpt dpt, float value) {
    return this->send_value_(group_address, Service::SERVICE_RESPONSE, dpt, value);
  }
  bool group_response_raw(uint16_t group_address, const uint8_t *data, size_t len, bool small_payload = false) {
    return this->send_raw_(group_address, Service::SERVICE_RESPONSE, data, len, small_payload);
  }
  bool group_read(uint16_t group_address);

  /// Decode the value of a write or response. Logs a warning and returns false when the payload does
  /// not have the length of the type.
  static bool decode_value(const Telegram &t, Dpt dpt, float &value);

  uint16_t get_individual_address() const { return this->individual_address_; }

 protected:
  // startup_index_ values above any index
  static constexpr uint16_t STARTUP_NOT_STARTED = 0xFFFF;
  static constexpr uint16_t STARTUP_WAITING = 0xFFFE;

  struct Listener {
    InstanceCallback<void(const Telegram &)> callback;
    uint16_t group_address;
    bool read_on_boot;
  };

  void on_telegram_(const Telegram &t);
  bool send_(Telegram &t);
  bool send_value_(uint16_t group_address, Service service, Dpt dpt, float value);
  bool send_raw_(uint16_t group_address, Service service, const uint8_t *data, size_t len, bool small_payload);

  KnxTransport *transport_;
  std::span<const uint16_t> listen_addresses_;
  FixedVector<uint16_t> group_filter_;
  LazyCallbackManager<void(const Telegram &)> telegram_callback_;
  [[no_unique_address]] SlotList<Listener, KNX_LISTENER_COUNT> listeners_;
  [[no_unique_address]] SlotList<InstanceCallback<bool()>, KNX_ANNOUNCER_COUNT> announcers_;
  uint16_t individual_address_;
  // Position in the pass made after the transport came up: first the listeners (read requests), then
  // the announcers. Or one of the STARTUP_* states.
  uint16_t startup_index_{STARTUP_NOT_STARTED};
};

}  // namespace esphome::knx
