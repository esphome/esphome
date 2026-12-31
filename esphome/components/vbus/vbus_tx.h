#pragma once

#include "esphome/core/defines.h"

#ifdef USE_VBUS_TX
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include <optional>

namespace esphome::vbus {

class VBus;

#ifdef USE_VBUS_SEND_ACTION
using DatagramResponseHandler = void (*)(const uint16_t &command, const uint16_t &source, const uint16_t &value_id,
                                         const uint32_t &value);
using DatagramErrorHandler = void (*)(const char *const &reason);
#endif

class VBusTransmitter final : public Component {
 public:
  explicit VBusTransmitter(VBus *receiver) : receiver_(receiver) {}
  void setup() override;
  void loop() override;
  void dump_config() override;
  void on_shutdown() override;
  void set_source(uint16_t source) { this->source_ = source; }
  void set_grant_source(uint16_t source) { this->grant_filter_ = source; }
  uint16_t get_source() const { return this->source_; }
  uint16_t get_active_grant_source() const { return this->grant_source_; }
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
  bool request_datagram(uint16_t command, uint16_t value_id, uint32_t value, bool expect_reply,
                        std::optional<uint16_t> destination = {}, DatagramResponseHandler response = nullptr,
                        DatagramErrorHandler error = nullptr);
#endif
  bool can_request_bus() const { return !this->stopped_ && this->state_ == State::STATE_IDLE; }
  bool request_bus();
  bool has_bus() const;
  bool waiting_for_grant() const {
    return this->state_ == State::STATE_WAIT_GRANT || this->state_ == State::STATE_CHECK_RELEASE_ECHO ||
           this->state_ == State::STATE_CONTEND;
  }
  // A reply can still arrive after the window for sending another request has closed.
  bool owns_bus(uint32_t grant_id) const;
  bool has_time(uint32_t grant_id, uint32_t duration) const;
  bool ready_to_send(uint32_t grant_id) { return grant_id == this->grant_id_ && this->has_bus() && this->can_send_(); }
  bool send_datagram(uint32_t grant_id, uint16_t command, uint16_t value_id, uint32_t value, bool expect_reply = true);
  void release_bus(uint32_t grant_id, bool timed_out = false);
  void cancel_bus() {
    // Suspending polling deliberately discards the reply.
    this->reply_state_ = ReplyState::NONE;
    this->stop_();
  }

  void observe_rx(size_t available);
  void observe_byte(uint8_t byte);
  void on_header(uint8_t protocol, uint16_t source, uint16_t destination);
  void on_datagram(uint16_t command, uint16_t source, uint16_t destination, uint16_t value_id, uint32_t value);

 protected:
  enum class State : uint8_t {
    STATE_IDLE,
    STATE_WAIT_GRANT,
    STATE_CONTEND,
    STATE_OWNED,
    STATE_CHECK_RELEASE_ECHO,
    STATE_REPORT_ERROR
  };
  bool can_send_();
  void send_(uint16_t destination, uint16_t command, uint16_t value_id, uint32_t value, bool expect_reply = false);
  void stop_(const char *reason = "bus_lost");

  VBus *receiver_;
  CallbackManager<void(uint32_t)> grant_callback_;
  size_t rx_unread_{0};
#ifdef USE_VBUS_SEND_ACTION
  DatagramResponseHandler response_{nullptr};
  DatagramErrorHandler error_{nullptr};
  const char *error_reason_{nullptr};
#endif
  uint32_t lease_duration_ms_{500};
  uint32_t requested_at_{0};
  uint32_t granted_at_{0};     // Count the lease from the RX check before the grant's final byte.
  uint32_t contention_at_{0};  // Start the quiet period when the grant is decoded.
  uint32_t observed_at_{0};    // Last UART RX check, even if the buffer was empty.
  uint32_t packet_at_{0};      // Time the parser saw the sync byte.
  uint32_t sent_at_{0};
  uint32_t grant_id_{0};
  uint32_t frame_value_{0};
#ifdef USE_VBUS_CS_PLUS
  uint32_t release_count_{0};
  uint32_t read_count_{0};
#ifdef USE_VBUS_CS_PLUS_WRITE
  uint32_t write_count_{0};
#endif
  uint32_t last_release_duration_{0};
#endif
  uint16_t source_{0x0020};
  uint16_t grant_filter_{0};
  uint16_t grant_source_{0};
  // The pending peer (zero means the grant source), then the last destination sent.
  uint16_t frame_destination_{0};
  uint16_t frame_command_{0};
  uint16_t frame_value_id_{0};
  State state_{State::STATE_IDLE};
#ifdef USE_VBUS_SEND_ACTION
  enum class PendingSend : uint8_t { NONE, ONE_WAY, EXPECT_REPLY };
  PendingSend pending_send_{PendingSend::NONE};
#endif
  bool observed_{false};  // At least one RX poll on the current UART connection.
  // An empty RX poll establishes freshness. A backlog or a gap over MAX_RX_AGE_MS invalidates it.
  bool rx_fresh_{false};
  bool packet_fresh_{false};           // The sync byte arrived with fresh RX while waiting for a grant.
  bool packet_pending_{false};         // No valid P2 datagram has completed since the last sync byte.
  bool release_echo_expected_{false};  // The previous release may echo during the next request.
  bool sent_{false};
  bool release_pending_{false};
  // An expired transaction still needs to drain a possible reply before releasing the bus.
  enum class ReplyState : uint8_t { NONE, PENDING, TIMED_OUT };
  ReplyState reply_state_{ReplyState::NONE};
  bool stopped_{false};
};

}  // namespace esphome::vbus
#endif
