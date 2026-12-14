#pragma once

#include "esphome/core/defines.h"

#ifdef USE_VBUS_POLLING
#include "vbus_transactions.h"
#include "vbus_tx.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"

namespace esphome::vbus {

class VBusPolling final : public PollingComponent {
 public:
  VBusPolling(VBusTransactions *transactions, VBusTransmitter *transmitter)
      : transactions_(transactions), transmitter_(transmitter) {}
  void setup() override;
  void update() override;
  void loop() override;
  void dump_config() override;
  void on_shutdown() override;
  void suspend();
  void resume();
  void set_batch_size(uint8_t size) { this->batch_size_ = size; }
  void register_value(uint16_t value_id, bool rx_only);
  bool queue_read(uint16_t value_id);
  bool queue_write(uint16_t value_id, uint32_t value, uint16_t command = 0x0200);
  template<typename F> void add_on_value_callback(F &&callback) {
    this->value_callback_.add(std::forward<F>(callback));
  }
  template<typename F> void add_on_result_callback(F &&callback) {
    this->result_callback_.add(std::forward<F>(callback));
  }

 protected:
  struct Value {
    uint32_t value;
    uint16_t id;
    bool rx_only : 1;
    bool pending : 1 {false};
    bool valid : 1 {false};
    bool expired : 1 {false};
  };
  struct Request {
    uint32_t value;
    uint32_t queued_at;
    uint16_t id;
    uint16_t command;
  };
  Value *find_value_(uint16_t value_id);
  bool pending_() const;
  void on_result_(uint32_t grant_id, uint16_t command, uint16_t value_id, uint32_t value, TransactionStatus status);
  void release_();

  VBusTransactions *transactions_;
  VBusTransmitter *transmitter_;
  CallbackManager<void(uint16_t, uint32_t)> value_callback_;
  CallbackManager<void(uint32_t, uint16_t, uint16_t, uint32_t, TransactionStatus)> result_callback_;
  StaticVector<Value, VBUS_POLL_VALUE_COUNT> values_;
  static constexpr size_t WRITE_QUEUE_SIZE = 16;
  StaticRingBuffer<Request, WRITE_QUEUE_SIZE> writes_;
  Request active_{};
  uint32_t grant_id_{0};
  uint32_t waiting_at_{0};
  size_t next_read_{0};
  uint8_t batch_size_{16};
  uint8_t reads_{0};
  bool in_flight_{false};
  bool waiting_{false};
  bool stopped_{false};
  bool suspended_{false};
};

}  // namespace esphome::vbus
#endif
