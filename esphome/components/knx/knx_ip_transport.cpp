#include "knx_ip_transport.h"
#ifdef USE_NETWORK
#include <cerrno>

#include "esphome/components/network/util.h"
#include "esphome/core/log.h"

namespace esphome::knx {

ESPHOME_LOG_TAG(TAG, "knx.ip");

static constexpr uint8_t MAX_RECEIVE_PER_LOOP = 32;
static constexpr int MULTICAST_TTL = 16;
// Flow control after a busy frame, KNX specification 3/8/5 "Routing", clause 2.3.5
static constexpr uint32_t BUSY_SEPARATE_MS = 10;       // busy frames closer than this count as one event
static constexpr uint32_t BUSY_RANDOM_STEP_MS = 50;    // random extra pause, per counted busy frame
static constexpr uint32_t BUSY_SLOW_STEP_MS = 100;     // time the count is kept, per counted busy frame
static constexpr uint32_t BUSY_DECAY_INTERVAL_MS = 5;  // then the count drops by one this often

void KnxIpTransport::dump_config() {
  ESP_LOGCONFIG(TAG,
                "  Transport: IP routing\n"
                "  Multicast Address: %s\n"
                "  Port: %u",
                this->multicast_address_, this->port_);
}

bool KnxIpTransport::open_() {
  auto sock = socket::socket_udp_loop_monitored(AF_INET, IPPROTO_IP);
  if (sock == nullptr) {
    ESP_LOGW(TAG, "Could not create socket: errno %d", errno);
    return false;
  }
  int enable = 1;
  // Other KNX software on the same host may use the port too
  sock->setsockopt(SOL_SOCKET, SO_REUSEADDR, &enable, sizeof(enable));
  struct sockaddr_storage local{};
  const socklen_t local_len =
      socket::set_sockaddr(reinterpret_cast<sockaddr *>(&local), sizeof(local), "0.0.0.0", this->port_);
  if (sock->setblocking(false) != 0 || sock->bind(reinterpret_cast<sockaddr *>(&local), local_len) != 0) {
    ESP_LOGW(TAG, "Could not bind port %u: errno %d", this->port_, errno);
    return false;
  }
  if (!socket::join_multicast_group(sock.get(), this->multicast_address_)) {
    ESP_LOGW(TAG, "Could not join %s: errno %d", this->multicast_address_, errno);
    return false;
  }
  // Without this the telegrams stop at the first router
  int ttl = MULTICAST_TTL;
  if (sock->setsockopt(IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof(ttl)) != 0) {
    ESP_LOGW(TAG, "Could not set multicast TTL: errno %d", errno);
  }
  this->socket_ = std::move(sock);
  this->receive_pending_ = true;
  ESP_LOGD(TAG, "Joined %s:%u", this->multicast_address_, this->port_);
  return true;
}

bool KnxIpTransport::send(const Telegram &t) {
  // An automation that runs when the network comes up can send before loop() has opened the socket
  if (this->socket_ == nullptr && (!network::is_connected() || !this->open_()))
    return false;
  return this->queue_.push(t);
}

void KnxIpTransport::close_() {
  this->socket_.reset();
  if (this->queue_.empty())
    return;
  // A command sent minutes late does more harm than one that is lost
  ESP_LOGW(TAG, "Discarded %u telegram(s) that were not sent yet", static_cast<unsigned>(this->queue_.size()));
  this->queue_.clear();
}

void KnxIpTransport::loop(uint32_t now) {
  if (!network::is_connected()) {
    if (this->socket_ != nullptr) {
      // The multicast membership is lost with the link; start again when it returns
      ESP_LOGD(TAG, "Network lost");
      this->close_();
      this->open_retry_.reset();
    }
    return;
  }
  if (this->socket_ == nullptr && (!this->open_retry_.allow(now) || !this->open_()))
    return;
  this->receive_(now);
  if (this->socket_ != nullptr)
    this->send_next_(now);
}

void KnxIpTransport::receive_(uint32_t now) {
  // ready() only reports new data once the socket was read until empty
  if (!this->receive_pending_ && !this->socket_->ready())
    return;
  this->receive_pending_ = true;
  uint8_t buf[KNXIP_RECEIVE_BUFFER_SIZE];
  for (uint8_t i = 0; i < MAX_RECEIVE_PER_LOOP; i++) {
    const ssize_t len = this->socket_->recvfrom(buf, sizeof(buf), nullptr, nullptr);
    if (len < 0) {
      this->receive_pending_ = false;
      if (errno != EAGAIN && errno != EWOULDBLOCK) {
        // The socket is broken; open_retry_ opens a new one
        ESP_LOGW(TAG, "Receive failed: errno %d, reopening", errno);
        this->close_();
      }
      return;
    }
    RoutingFrame frame;
    switch (knxip_decode(buf, static_cast<size_t>(len), frame)) {
      case FrameType::FRAME_TYPE_TELEGRAM:
        if (this->on_telegram_.is_set())
          this->on_telegram_.invoke(frame.telegram);
        break;
      case FrameType::FRAME_TYPE_BUSY:
        this->on_busy_(now, frame.value);
        break;
      case FrameType::FRAME_TYPE_LOST_MESSAGE:
        ESP_LOGW(TAG, "A router dropped %u telegram(s)", frame.value);
        break;
      case FrameType::FRAME_TYPE_INVALID:
        ESP_LOGV(TAG, "Dropped a damaged datagram of %d bytes", static_cast<int>(len));
        break;
      case FrameType::FRAME_TYPE_IGNORED:
        break;
    }
  }
}

void KnxIpTransport::on_busy_(uint32_t now, uint16_t wait_ms) {
  if (this->busy_count_ == 0 || now - this->last_busy_ > BUSY_SEPARATE_MS) {
    if (this->busy_count_ < UINT8_MAX)
      this->busy_count_++;
  }
  this->last_busy_ = now;
  const uint32_t until = now + wait_ms + random_uint32() % (this->busy_count_ * BUSY_RANDOM_STEP_MS + 1);
  // A second busy frame can lengthen the pause but not shorten it
  if (!this->busy_ || static_cast<int32_t>(until - this->busy_until_) > 0)
    this->busy_until_ = until;
  this->busy_ = true;
  this->busy_decay_at_ = this->busy_until_ + this->busy_count_ * BUSY_SLOW_STEP_MS;
  ESP_LOGD(TAG, "Router busy, pausing for %u ms", static_cast<unsigned>(this->busy_until_ - now));
}

void KnxIpTransport::send_next_(uint32_t now) {
  while (this->busy_count_ > 0 && static_cast<int32_t>(now - this->busy_decay_at_) >= 0) {
    this->busy_count_--;
    this->busy_decay_at_ += BUSY_DECAY_INTERVAL_MS;
  }
  // Cleared even with nothing to send: a pause left set would look like a new one once millis() wraps
  if (this->busy_ && static_cast<int32_t>(now - this->busy_until_) >= 0)
    this->busy_ = false;
  if (this->busy_ || this->queue_.empty() || !this->send_gap_.ready(now))
    return;
  uint8_t buf[MAX_KNXIP_FRAME];
  const size_t len = knxip_encode(this->queue_.front(), buf, sizeof(buf));
  struct sockaddr_storage dest{};
  const socklen_t dest_len =
      socket::set_sockaddr(reinterpret_cast<sockaddr *>(&dest), sizeof(dest), this->multicast_address_, this->port_);
  if (len != 0 && this->socket_->sendto(buf, len, 0, reinterpret_cast<sockaddr *>(&dest), dest_len) < 0) {
    if (errno == ENOMEM || errno == EAGAIN || errno == EWOULDBLOCK)
      return;  // no buffer free right now, try again on the next pass
    ESP_LOGW(TAG, "Send failed: errno %d", errno);
  }
  ESP_LOGV(TAG, "Sent %u bytes, %u left in the queue", static_cast<unsigned>(len),
           static_cast<unsigned>(this->queue_.size() - 1));
  this->queue_.pop();
  this->send_gap_.mark(now);
}

}  // namespace esphome::knx
#endif  // USE_NETWORK
