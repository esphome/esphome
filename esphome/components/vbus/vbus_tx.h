#pragma once

#include "esphome/core/defines.h"

#ifdef USE_VBUS_TX
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"

namespace esphome::vbus {

class VBus;

class VBusTransmitter final : public Component {
 public:
  explicit VBusTransmitter(VBus *receiver) : receiver_(receiver) {}
  void setup() override;
  void loop() override;
  void dump_config() override;
  void on_shutdown() override;
  void set_source(uint16_t source) { this->source_ = source; }
  void set_destination(uint16_t destination) { this->destination_ = destination; }
  uint16_t get_source() const { return this->source_; }
  uint16_t get_destination() const { return this->destination_; }
#ifdef USE_VBUS_CS_PLUS
  uint32_t get_release_count() const { return this->release_count_; }
  uint32_t get_read_count() const { return this->read_count_; }
#ifdef USE_VBUS_CS_PLUS_WRITE
  uint32_t get_write_count() const { return this->write_count_; }
#endif
  uint32_t get_last_release_duration() const { return this->last_release_duration_; }
#endif
  void set_lease_duration(uint32_t duration) { this->lease_duration_ms_ = duration; }
  template<typename F> void add_on_bus_grant_callback(F &&callback) {
    this->grant_callback_.add(std::forward<F>(callback));
  }

#ifdef USE_VBUS_SEND_ACTION
  bool request_datagram(uint16_t command, uint16_t value_id, uint32_t value, bool expect_reply);
#endif
  bool can_request_bus() const { return !this->stopped_ && this->state_ == State::STATE_IDLE; }
  bool request_bus();
  bool has_bus() const;
  bool waiting_for_grant() const {
    return this->state_ == State::STATE_WAIT_GRANT || this->state_ == State::STATE_CHECK_RELEASE_ECHO ||
           this->state_ == State::STATE_CONTEND;
  }
  bool owns_bus(uint32_t grant_id) const;
  bool has_time(uint32_t grant_id, uint32_t duration) const;
  bool ready_to_send(uint32_t grant_id) { return grant_id == this->grant_id_ && this->has_bus() && this->can_send_(); }
  bool send_datagram(uint32_t grant_id, uint16_t command, uint16_t value_id, uint32_t value, bool expect_reply = true);
  void release_bus(uint32_t grant_id);
  void cancel_bus() { this->stop_(); }

  void observe_rx(size_t available);
  void observe_byte(uint8_t byte);
  void on_header(uint8_t protocol, uint16_t source, uint16_t destination);
  void on_datagram(uint16_t command, uint16_t source, uint16_t destination, uint16_t value_id, uint32_t value);

 protected:
  enum class State : uint8_t { STATE_IDLE, STATE_WAIT_GRANT, STATE_CONTEND, STATE_OWNED, STATE_CHECK_RELEASE_ECHO };
  bool can_send_();
  void send_(uint16_t command, uint16_t value_id, uint32_t value, bool expect_reply = false);
  void stop_(bool warn_unsent = true);

  VBus *receiver_;
  uint16_t source_{0x0020};
  uint16_t destination_{0};
  uint32_t lease_duration_ms_{500};
  State state_{State::STATE_IDLE};
  uint32_t requested_at_{0};
  uint32_t granted_at_{0};
  uint32_t contention_at_{0};
  uint32_t observed_at_{0};
  uint32_t packet_at_{0};
  uint32_t sent_at_{0};
#ifdef USE_VBUS_SEND_ACTION
  enum class PendingSend : uint8_t { NONE, ONE_WAY, EXPECT_REPLY };
  PendingSend pending_send_{PendingSend::NONE};
#endif
  // Pending payload while acquiring the bus, then the last frame for echo/reply checks.
  uint16_t frame_command_{0};
  uint16_t frame_value_id_{0};
  uint32_t frame_value_{0};
  uint32_t grant_id_{0};
#ifdef USE_VBUS_CS_PLUS
  uint32_t release_count_{0};
  uint32_t read_count_{0};
#ifdef USE_VBUS_CS_PLUS_WRITE
  uint32_t write_count_{0};
#endif
  uint32_t last_release_duration_{0};
#endif
  size_t rx_unread_{0};
  bool observed_{false};
  bool rx_fresh_{false};
  bool packet_fresh_{false};
  bool packet_pending_{false};
  bool release_echo_expected_{false};
  bool sent_{false};
  bool release_pending_{false};
  bool awaiting_reply_{false};
  bool stopped_{false};
  CallbackManager<void(uint32_t)> grant_callback_;
};

}  // namespace esphome::vbus
#endif
