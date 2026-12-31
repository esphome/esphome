#pragma once

#include "esphome/core/defines.h"

#ifdef USE_VBUS_TRANSACTIONS
#include <algorithm>
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"

namespace esphome::vbus {

class VBus;
class VBusTransmitter;

enum class TransactionStatus : uint8_t {
  TRANSACTION_STATUS_SUCCESS,
  TRANSACTION_STATUS_TIMEOUT,
  TRANSACTION_STATUS_BUS_LOST,
  TRANSACTION_STATUS_VERIFY_MISMATCH,
  TRANSACTION_STATUS_CANCELLED,
};

class VBusTransactions final : public Component {
 public:
  VBusTransactions(VBus *receiver, VBusTransmitter *transmitter) : receiver_(receiver), transmitter_(transmitter) {}
  void setup() override;
#ifdef USE_VBUS_TRANSACTION_ACTION
  void enable_standalone();
  bool request_value(uint16_t command, uint16_t value_id, uint32_t value);
#endif
  void loop() override;
  void dump_config() override;
  void on_shutdown() override;
  void cancel();
  void set_response_timeout(uint32_t timeout) { this->response_timeout_ms_ = timeout; }
  bool read_value(uint32_t grant_id, uint16_t value_id) { return this->start_(grant_id, 0x0300, value_id, 0); }
  bool write_value(uint32_t grant_id, uint16_t value_id, uint32_t value, uint16_t command = 0x0200);
  uint32_t get_response_timeout() const { return this->response_timeout_ms_; }
  uint32_t verify_send_timeout() const { return std::min(this->response_timeout_ms_, uint32_t{50}); }
  uint32_t write_budget() const { return 2 * this->response_timeout_ms_ + this->verify_send_timeout(); }
  bool is_busy() const { return this->phase_ != Phase::PHASE_IDLE; }
  template<typename F> void add_on_result_callback(F &&callback) {
    this->result_callback_.add(std::forward<F>(callback));
  }

 protected:
  enum class Phase : uint8_t {
    PHASE_IDLE,
    PHASE_READ,
    PHASE_WRITE_ACK,
    PHASE_VERIFY_SEND,
    PHASE_VERIFY_REPLY,
    PHASE_WAIT_GRANT
  };
  bool start_(uint32_t grant_id, uint16_t command, uint16_t value_id, uint32_t value);
  void on_datagram_(uint16_t command, uint16_t source, uint16_t destination, uint16_t value_id, uint32_t value);
  void finish_(TransactionStatus status, uint32_t value = 0);

  VBus *receiver_;
  VBusTransmitter *transmitter_;
  CallbackManager<void(uint32_t, uint16_t, uint16_t, uint32_t, TransactionStatus)> result_callback_;
  uint32_t response_timeout_ms_{100};
  // Each phase has its own deadline, including the wait to send a verification read.
  uint32_t phase_at_{0};
  uint32_t grant_id_{0};
  uint32_t requested_value_{0};
  uint16_t command_{0};
  uint16_t value_id_{0};
  Phase phase_{Phase::PHASE_IDLE};
  bool stopped_{false};
#ifdef USE_VBUS_TRANSACTION_ACTION
  bool release_after_result_{false};
#endif
};

}  // namespace esphome::vbus
#endif
