#include "tcp_uart.h"

#include "esphome/core/application.h"
#include "esphome/core/log.h"

#include <algorithm>
#include <cinttypes>
#include <cstring>

namespace esphome::tcp_uart {

ESPHOME_LOG_TAG(TAG, "tcp_uart");

#ifdef USE_TCP_UART_MAX_CONNECTIONS
// Longer than a few Wi-Fi retransmissions, which can stall the send for seconds.
static constexpr uint32_t TX_STALL_TIMEOUT_MS = 5000;
#endif

#ifdef USE_TCP_UART_MAX_CONNECTIONS
void TcpUart::set_max_connections(uint8_t count) {
  this->extra_.init(count - 1);
  for (uint8_t i = 1; i < count; i++) {
    this->extra_.emplace_back();
  }
}
#endif

void TcpUart::setup() {
  this->link_.begin(TAG);
#ifdef USE_TCP_UART_MAX_CONNECTIONS
  for (auto &link : this->extra_) {
    link.begin(TAG);
    link.set_idle_timeout(this->link_.idle_timeout());
  }
#endif
#ifdef USE_NOISE_STREAM_RUNTIME_KEY
  // Without a key the link stays closed: a client does not dial, a server does not listen
  if (this->noise_ != nullptr && !this->noise_->load_key()) {
    this->disable_loop();
  }
#endif
#ifdef USE_SOCKET_TCP_LISTENER
  this->listener_.begin(TAG);
#endif
#ifdef USE_BINARY_SENSOR
  PUBLISH_STATE(this->connected_binary_sensor_, false);
#endif
#ifdef USE_SENSOR
  PUBLISH_STATE(this->disconnects_sensor_, 0);
#endif
}

#ifdef USE_NOISE_STREAM_RUNTIME_KEY
void TcpUart::set_encryption_key(const std::string &key) {
  if (this->noise_ != nullptr && this->noise_->set_key(this->link_, key)) {
    this->enable_loop();
  }
}
#endif

void TcpUart::dump_config() {
  ESP_LOGCONFIG(TAG,
                "TCP UART:\n"
                "  %s: %s:%u\n"
                "  Reconnect Interval: %" PRIu32 "ms\n"
                "  Timeout: %" PRIu32 "ms",
                this->server_ ? LOG_STR_LITERAL("Listen") : LOG_STR_LITERAL("Host"),
                this->server_ ? LOG_STR_LITERAL("*") : this->link_.host(), this->link_.port(),
                this->link_.reconnect_interval(), this->link_.idle_timeout());
#ifdef USE_TCP_UART_MAX_CONNECTIONS
  if (!this->extra_.empty()) {
    ESP_LOGCONFIG(TAG,
                  "  Max Connections: %u\n"
                  "  Turn Timeout: %ums",
                  this->slot_count_(), this->turn_timeout_ms_);
  }
#endif
#ifdef USE_NOISE_STREAM
  if (this->noise_ != nullptr) {
    this->noise_->dump_config();
  }
#endif
#ifdef USE_SOCKET_TCP_LISTENER
  this->listener_.dump_config();
#endif
#ifdef USE_BINARY_SENSOR
  LOG_BINARY_SENSOR("  ", "Connected", this->connected_binary_sensor_);
#endif
#ifdef USE_SENSOR
  LOG_SENSOR("  ", "Disconnects", this->disconnects_sensor_);
#endif
}

void TcpUart::on_shutdown() {
  this->link_.close();
#ifdef USE_TCP_UART_MAX_CONNECTIONS
  for (auto &link : this->extra_) {
    link.close();
  }
#endif
#ifdef USE_SOCKET_TCP_LISTENER
  this->listener_.close();
#endif
}

bool TcpUart::is_connected() {
#ifdef USE_TCP_UART_MAX_CONNECTIONS
  for (auto &link : this->extra_) {
    if (link.connected()) {
      return true;
    }
  }
#endif
  return this->session_up_(this->link_);
}

void TcpUart::publish_connected_(bool up) {
#ifdef USE_BINARY_SENSOR
  PUBLISH_STATE(this->connected_binary_sensor_, up);
#endif
}

void TcpUart::count_disconnect_() {
#ifdef USE_SENSOR
  if (this->disconnects_sensor_ != nullptr) {
    this->disconnects_++;
    this->disconnects_sensor_->publish_state(this->disconnects_);
  }
#endif
}

void TcpUart::close_turn() {
#ifdef USE_TCP_UART_MAX_CONNECTIONS
  if (!this->extra_.empty()) {
    const uint8_t slot = this->holder_ != NO_SLOT ? this->holder_ : this->tx_slot_;
    if (slot != NO_SLOT) {
      this->slot_(slot).close();
      this->slot_edge_(slot);
    }
    return;
  }
#endif
  // Its bytes stay readable after a drop, but the consumer closes because it cannot parse them.
  this->rx_start_ = this->rx_end_ = 0;
#ifdef USE_NOISE_STREAM
  if (this->noise_ != nullptr) {
    // The server may take the next client before up() sees this close.
    this->noise_->reset();
  }
#endif
  if (!this->link_.connected()) {
    // Already closed: another attempt mark would push the reconnect back.
    return;
  }
  this->link_.close();
  // A dropped link waits the reconnect interval before the next attempt; so does this close.
  this->link_.note_attempt();
}

void TcpUart::sync_link_(bool up) {
  this->link_was_up_ = up;
  // Each session is a turn of its own.
  this->turn_++;
  // A hold belongs to the session that took it.
  this->held_ = false;
  if (up) {
    // Unread bytes of the last session stay readable while down, never into the next one.
    this->rx_start_ = this->rx_end_ = 0;
    // Read in the first pass: a handshake's last read can leave session bytes the socket's ready flag does not show
    this->rx_pending_ = true;
  }
  this->publish_connected_(up);
  // Only edges get here, so down is the falling edge.
  if (!up) {
    this->count_disconnect_();
  }
}

size_t TcpUart::read_socket_(Link &link, size_t limit) {
  if (this->rx_start_ != 0) {
    this->rx_end_ -= this->rx_start_;
    std::memmove(this->rx_, this->rx_ + this->rx_start_, this->rx_end_);
    this->rx_start_ = 0;
  }
  size_t room = std::min(RX_BUFFER_SIZE - this->rx_end_, limit);
  if (room == 0) {
    // Unread bytes are waiting on the consumer. The peer is not idle.
    link.note_io();
    return 0;
  }
  ssize_t count = this->read_link_(link, this->rx_ + this->rx_end_, room);
  if (count <= 0) {
    // Nothing left in the socket, or the link dropped (-1, seen by the edge check on the next loop).
    this->rx_pending_ = false;
    return 0;
  }
  this->rx_end_ += static_cast<uint16_t>(count);
  this->rx_pending_ = static_cast<size_t>(count) == room;
  return static_cast<size_t>(count);
}

void TcpUart::poll_client_() {
#ifdef USE_NOISE_STREAM_INITIATOR
  if (this->noise_ != nullptr && this->noise_->holding()) {
    // After a failed handshake no connection starts until the hold ends
    return;
  }
#endif
  this->link_.poll();
}

void TcpUart::loop() {
#ifdef USE_TCP_UART_MAX_CONNECTIONS
  if (!this->extra_.empty()) {
    // Nothing to do with no client and none waiting.
    bool waiting = this->listener_.poll_listen(this->link_, this->slot_count_());
    if (waiting || this->up_mask_ != 0) {
      this->loop_pool_(waiting);
    }
    return;
  }
#endif
#ifdef USE_SOCKET_TCP_LISTENER
  if (this->server_) {
    // link_was_up_ holds the accept until the previous drop's edge has run,
    // so the sensor sees the disconnect and the new session's edge clears RX.
    this->listener_.poll(this->link_, !this->link_was_up_);
  } else {
    this->poll_client_();
  }
#else
  this->poll_client_();
#endif
  bool up = this->link_up_();
  if (up != this->link_was_up_) {
    this->sync_link_(up);
  }
  if (!this->link_was_up_) {
    return;
  }
  if (this->rx_pending_ || this->link_.ready()) {
    this->read_socket_(this->link_);
  }
  this->flush_link_(this->link_);
  if (this->held_) {
    // The peer waits for its reply.
    this->link_.note_io();
  }
  this->link_.check_idle();
}

#ifdef USE_TCP_UART_MAX_CONNECTIONS
void TcpUart::loop_pool_(bool waiting) {
  const uint32_t now = App.get_loop_component_start_time();
  const uint8_t count = this->slot_count_();
  for (uint8_t i = 0; i < count; i++) {
    if (this->slot_(i).connected() != ((this->up_mask_ & (1u << i)) != 0)) {
      this->slot_edge_(i);
    }
  }
  if (waiting) {
    this->accept_slot_(now);
  }
  if (this->holder_ != NO_SLOT) {
    // After release_turn() only the bytes already read are left to consume, and the rest of a request started in them.
    if ((!this->release_ || (this->rest_ != 0 && !this->held_)) &&
        (this->rx_pending_ || this->slot_(this->holder_).ready())) {
      this->read_holder_(now);
    }
    if (this->rest_ != 0 && this->available() == RX_BUFFER_SIZE) {
      // No room to read the rest, so the released turn waits on the consumer, not on its peer.
      this->last_traffic_ms_ = now;
    }
    // Unread bytes keep the turn until it is released, and a released turn until they are consumed. Only the rest of a
    // request started in them that never came ends a released turn with the timeout.
    const bool quiet = now - this->last_traffic_ms_ >= this->turn_timeout_ms_;
    const bool over =
        this->release_ ? (this->rest_ != 0 ? quiet : this->available() == 0) : (this->available() == 0 && quiet);
    if (!this->held_ && over) {
      this->end_turn_(now);
    }
  }
  if (this->holder_ == NO_SLOT) {
    this->pick_holder_(now);
  }
  for (uint8_t i = 0; i < count; i++) {
    Link &link = this->slot_(i);
    this->flush_link_(link);
    // Bytes still waiting in its socket, for their turn or for room, are not a quiet peer. Nor is the holder's peer
    // while its bytes wait on the consumer or a held turn waits for its reply.
    const bool busy = (this->pending_mask_ & (1u << i)) != 0 ||
                      (i == this->holder_ && (this->rx_pending_ || this->held_ || this->available() != 0));
    if (busy || link.ready()) {
      link.note_io();
    }
    link.check_idle();
  }
}

void TcpUart::slot_edge_(uint8_t i) {
  const uint8_t bit = 1u << i;
  const bool was_up = this->up_mask_ != 0;
  if (this->slot_(i).connected()) {
    this->up_mask_ |= bit;
  } else {
    this->up_mask_ &= ~bit;
    this->pending_mask_ &= ~bit;
    if (i == this->holder_) {
      // Its unread bytes never reach another connection; the next turn goes round from it, as after end_turn_().
      this->rx_start_ = this->rx_end_ = 0;
      this->rx_pending_ = false;
      this->last_holder_ = i;
      this->holder_ = NO_SLOT;
    }
    if (i == this->tx_slot_) {
      // The holder or the last holder closed: the turn that writes belong to is over.
      this->tx_slot_ = NO_SLOT;
      this->turn_++;
    }
    this->count_disconnect_();
  }
  if ((this->up_mask_ != 0) != was_up) {
    this->publish_connected_(!was_up);
  }
}

void TcpUart::accept_slot_(uint32_t now) {
  auto sock = this->listener_.accept(this->link_);
  if (sock == nullptr) {
    return;
  }
  const uint8_t count = this->slot_count_();
  uint8_t slot = NO_SLOT;
  uint8_t quietest = NO_SLOT;
  bool quietest_waits = false;
  uint32_t quietest_idle = 0;
  for (uint8_t i = 0; i < count; i++) {
    Link &link = this->slot_(i);
    if (!link.connected()) {
      slot = i;
      break;
    }
    if (i == this->holder_) {
      continue;
    }
    // The last holder keeps its connection while its reply still sits in the shared TX buffer.
    if (i == this->tx_slot_ && link.tx_free() != Link::TX_BUFFER_SIZE) {
      continue;
    }
    // A connection with bytes waiting for its turn is not idle.
    const bool waiting = (this->pending_mask_ & (1u << i)) != 0 || link.ready();
    const uint32_t idle = now - link.last_io();
    if (quietest == NO_SLOT || (quietest_waits && !waiting) || (waiting == quietest_waits && idle > quietest_idle)) {
      quietest = i;
      quietest_waits = waiting;
      quietest_idle = idle;
    }
  }
  if (slot == NO_SLOT) {
    if (quietest == NO_SLOT) {
      return;
    }
    // A full pool closes the quietest connection other than the holder and a last holder whose reply still sits in the
    // shared TX buffer. Of the rest, one waiting for its turn is closed only when all of them wait; Modbus TCP
    // [4.2.1.1] asks for the oldest unused one.
    ESP_LOGI(TAG, "All %u connections in use, closing the quietest", count);
    slot = quietest;
    this->slot_(slot).close();
    this->slot_edge_(slot);
  }
  this->slot_(slot).adopt(std::move(sock));
  this->slot_edge_(slot);
}

void TcpUart::pick_holder_(uint32_t now) {
  if (this->tx_slot_ != NO_SLOT && !this->tx_drained_(now)) {
    return;
  }
  const uint8_t count = this->slot_count_();
  for (uint8_t step = 1; step <= count; step++) {
    const uint8_t i = (this->last_holder_ + step) % count;
    Link &link = this->slot_(i);
    const uint8_t bit = 1u << i;
    if (!link.connected() || ((this->pending_mask_ & bit) == 0 && !link.ready())) {
      continue;
    }
    this->holder_ = i;
    this->held_ = false;
    this->release_ = false;
    this->rest_ = 0;
    this->rx_start_ = this->rx_end_ = 0;
    this->rx_pending_ = (this->pending_mask_ & bit) != 0;
    this->pending_mask_ &= ~bit;
    this->last_traffic_ms_ = now;
    this->read_holder_(now);
    if (this->available() == 0 && !this->rx_pending_) {
      // A read that stopped exactly at the rest of a request marks bytes pending that may not be there: no empty turn.
      this->holder_ = NO_SLOT;
      continue;
    }
    this->tx_slot_ = i;
    this->turn_++;
    return;
  }
}

bool TcpUart::tx_drained_(uint32_t now) {
  Link &link = this->slot_(this->tx_slot_);
  if (this->flush_link_(link)) {
    // Bytes that reach the last holder after the buffer emptied get a stall clock of their own.
    this->tx_moved_ms_ = now;
    return true;
  }
  const uint16_t room = static_cast<uint16_t>(link.tx_free());
  if (room != this->tx_free_seen_) {
    this->tx_free_seen_ = room;
    this->tx_moved_ms_ = now;
    return false;
  }
  if (now - this->tx_moved_ms_ < TX_STALL_TIMEOUT_MS) {
    return false;
  }
  const uint8_t count = this->slot_count_();
  for (uint8_t i = 0; i < count; i++) {
    Link &other = this->slot_(i);
    if (i == this->tx_slot_ || !other.connected() || ((this->pending_mask_ & (1u << i)) == 0 && !other.ready())) {
      continue;
    }
    // Another client waits. The rest of this reply cannot go to another connection, so closing is the only way out.
    ESP_LOGW(TAG, "Connection took no bytes for %" PRIu32 "ms while another waits, closing", now - this->tx_moved_ms_);
    link.close();
    this->slot_edge_(this->tx_slot_);
    return true;
  }
  return false;
}

void TcpUart::read_holder_(uint32_t now) {
  // A released turn reads no more than the rest that release_turn() named.
  const size_t count = this->read_socket_(this->slot_(this->holder_), this->release_ ? this->rest_ : RX_BUFFER_SIZE);
  if (count != 0) {
    this->last_traffic_ms_ = now;
    if (this->release_) {
      this->rest_ -= static_cast<uint16_t>(count);
    }
  }
}

void TcpUart::end_turn_(uint32_t now) {
  // The stall clock of the reply in the TX buffer starts with the turn's end.
  this->tx_moved_ms_ = now;
  // Bytes left in the socket keep their place for the next turn.
  if (this->rx_pending_) {
    this->pending_mask_ |= 1u << this->holder_;
    this->rx_pending_ = false;
  }
  // A request the released turn left incomplete never reaches another connection.
  const bool incomplete = this->rest_ != 0;
  const uint8_t slot = this->holder_;
  this->rx_start_ = this->rx_end_ = 0;
  this->last_holder_ = slot;
  this->holder_ = NO_SLOT;
  this->held_ = false;
  this->release_ = false;
  this->rest_ = 0;
  if (incomplete) {
    // Its rest would come in later as the start of a request, so the frame boundary is lost with it.
    ESP_LOGW(TAG, "Request incomplete after the turn timeout, closing the connection");
    this->slot_(slot).close();
    this->slot_edge_(slot);
  }
}
#endif

void TcpUart::write_array(const uint8_t *data, size_t len) {
  Link *link = this->tx_link_();
  size_t queued = link != nullptr ? this->queue_link_(*link, data, len) : 0;
#ifdef USE_TCP_UART_MAX_CONNECTIONS
  if (queued != 0 && this->holder_ != NO_SLOT) {
    this->last_traffic_ms_ = App.get_loop_component_start_time();
  }
#endif
  if (queued < len && this->drop_log_.allow(App.get_loop_component_start_time())) {
    // With clients open, writes find no connection before the first turn and after the last holder closed.
    ESP_LOGW(TAG, "%s, dropped %u bytes",
             link != nullptr && this->session_up_(*link) ? LOG_STR_LITERAL("TX buffer full")
             : this->is_connected()                      ? LOG_STR_LITERAL("No connection holds the turn")
                                                         : LOG_STR_LITERAL("Not connected"),
             static_cast<unsigned>(len - queued));
  }
}

bool TcpUart::peek_byte(uint8_t *data) {
  if (this->rx_start_ == this->rx_end_) {
    return false;
  }
  *data = this->rx_[this->rx_start_];
  return true;
}

bool TcpUart::read_array(uint8_t *data, size_t len) {
  if (this->available() < len) {
    return false;
  }
  std::memcpy(data, this->rx_ + this->rx_start_, len);
  this->consume(len);
  return true;
}

uart::UARTFlushResult TcpUart::flush() {
  Link *link = this->tx_link_();
  if (link == nullptr) {
    return uart::UARTFlushResult::UART_FLUSH_RESULT_FAILED;
  }
  bool emptied = this->flush_link_(*link);
  if (!this->session_up_(*link)) {
    // A down link cannot have delivered anything, whether this flush dropped
    // it or an earlier loop() write did.
    return uart::UARTFlushResult::UART_FLUSH_RESULT_FAILED;
  }
  return emptied ? uart::UARTFlushResult::UART_FLUSH_RESULT_SUCCESS : uart::UARTFlushResult::UART_FLUSH_RESULT_TIMEOUT;
}

}  // namespace esphome::tcp_uart
