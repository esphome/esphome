#pragma once

#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "knx_protocol.h"
#include "knx_transport.h"

namespace esphome::knx {

/// Connects automations to a transport. Knows group addresses, not frames or media.
class KnxHub final : public Component {
 public:
  KnxHub(KnxTransport *transport, uint16_t individual_address)
      : transport_(transport), individual_address_(individual_address) {}

  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::AFTER_CONNECTION; }

  template<typename F> void add_on_telegram_callback(F &&callback) {
    this->telegram_callback_.add(std::forward<F>(callback));
  }

  // All return false when the value cannot be encoded, the transport is not ready or its queue is full.
  bool group_write(uint16_t group_address, Dpt dpt, float value) {
    return this->send_value_(group_address, Service::SERVICE_WRITE, dpt, value);
  }
  bool group_response(uint16_t group_address, Dpt dpt, float value) {
    return this->send_value_(group_address, Service::SERVICE_RESPONSE, dpt, value);
  }
  bool group_read(uint16_t group_address);

 protected:
  static constexpr uint32_t OWN_ADDRESS_LOG_MS = 60000;

  void on_telegram_(const Telegram &t);
  bool send_(Telegram &t);
  bool send_value_(uint16_t group_address, Service service, Dpt dpt, float value);

  KnxTransport *transport_;
  LazyCallbackManager<void(const Telegram &)> telegram_callback_;
  RateLimiter<OWN_ADDRESS_LOG_MS> own_address_log_;
  uint16_t individual_address_;
};

}  // namespace esphome::knx
