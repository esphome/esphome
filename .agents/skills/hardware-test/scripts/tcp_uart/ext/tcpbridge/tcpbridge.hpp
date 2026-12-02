#pragma once
// Bench harness: tcp_uart consumer that forwards requests to a UART and the replies back, plus a responder at the
// far end of the wire. Frame and command formats: reference/recipes/tcp_uart.md.
#include "esphome/core/application.h"
#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/components/tcp_uart/tcp_uart.h"
#include "esphome/components/uart/uart_component.h"
#ifdef USE_ESP32
#include <lwip/sockets.h>
#include <fcntl.h>
#endif

namespace esphome::tcpbridge {

static const char *const BTAG = "tcpb";

// In-memory UART pair for boards without a wire: bytes written to one end are read from the other.
class MemUart : public uart::UARTComponent {
 public:
  void set_peer(MemUart *p) { this->peer_ = p; }
  void write_array(const uint8_t *data, size_t len) override {
    for (size_t i = 0; i < len; i++)
      this->peer_->push_(data[i]);
  }
  bool peek_byte(uint8_t *data) override {
    if (this->len_ == 0)
      return false;
    *data = this->buf_[this->head_];
    return true;
  }
  bool read_array(uint8_t *data, size_t len) override {
    if (this->len_ < len)
      return false;
    for (size_t i = 0; i < len; i++) {
      data[i] = this->buf_[this->head_];
      this->head_ = (this->head_ + 1) % sizeof(this->buf_);
      this->len_--;
    }
    return true;
  }
  size_t available() override { return this->len_; }
  uart::UARTFlushResult flush() override { return uart::UARTFlushResult::UART_FLUSH_RESULT_SUCCESS; }
#ifdef USE_UART_LOAD_SETTINGS
  void load_settings(bool dump_config) override {}
  using UARTComponent::load_settings;
#endif

 protected:
  void check_logger_conflict() override {}
  void push_(uint8_t b) {
    if (this->len_ == sizeof(this->buf_))
      return;
    this->buf_[(this->head_ + this->len_) % sizeof(this->buf_)] = b;
    this->len_++;
  }
  MemUart *peer_{nullptr};
  uint8_t buf_[128]{};
  size_t head_{0};
  size_t len_{0};
};

class TcpBridge : public Component {
 public:
  void use_mem_uarts() {
    this->mem_a_.set_peer(&this->mem_b_);
    this->mem_b_.set_peer(&this->mem_a_);
    this->dev_ = &this->mem_a_;
    this->resp_ = &this->mem_b_;
  }
  void set_tcp(tcp_uart::TcpUart *t) { this->tcp_ = t; }
  void set_dev(uart::UARTComponent *u) { this->dev_ = u; }
  void set_resp(uart::UARTComponent *u) { this->resp_ = u; }
  void set_self_port(uint16_t p) { this->self_port_ = p; }
  float get_setup_priority() const override { return setup_priority::LATE; }

  void setup() override {
    this->hf_.start();
    // Self test of the wire: one byte from dev to resp and back.
    drain_(this->resp_);
    drain_(this->dev_);
    this->dev_->write_byte(0xA5);
    this->resp_->write_byte(0x5A);
    uint32_t t0 = millis();
    bool a = false, b = false;
    while (millis() - t0 < 100 && !(a && b)) {
      uint8_t x;
      if (this->resp_->available() && this->resp_->read_byte(&x) && x == 0xA5)
        a = true;
      if (this->dev_->available() && this->dev_->read_byte(&x) && x == 0x5A)
        b = true;
      delay(1);
    }
    ESP_LOGI(BTAG, "WIRE dev->resp %s resp->dev %s", a ? LOG_STR_LITERAL("OK") : LOG_STR_LITERAL("FAIL"),
             b ? LOG_STR_LITERAL("OK") : LOG_STR_LITERAL("FAIL"));
    this->min_heap_ = free_heap_();
  }

  void loop() override {
    const uint32_t now = App.get_loop_component_start_time();
    if (this->reboot_at_ != 0 && (int32_t) (now - this->reboot_at_) >= 0) {
      this->reboot_at_ = 0;
      ESP_LOGI(BTAG, "REBOOT now, tcp available=%u", (unsigned) this->tcp_->available());
      App.safe_reboot();
    }
    this->bridge_(now);
    this->responder_(now);
#ifdef USE_ESP32
    this->rogue_(now);
#endif
    if (now - this->last_stat_ >= 10000) {
      this->last_stat_ = now;
      uint32_t h = free_heap_();
      if (h < this->min_heap_)
        this->min_heap_ = h;
      ESP_LOGI(BTAG,
               "STAT up=%u done=%u timeouts=%u pdrop=%u junk=%u rbad=%u cmds=%u hand_n=%u hand_min=%u hand_avg=%u "
               "hand_max=%u same_n=%u stale=%u heap=%u minheap=%u turn=%u conn=%d",
               (unsigned) (now / 1000), (unsigned) this->done_, (unsigned) this->timeouts_, (unsigned) this->pdrop_,
               (unsigned) this->junk_, (unsigned) this->rbad_, (unsigned) this->cmds_, (unsigned) this->hand_n_,
               (unsigned) (this->hand_n_ ? this->hand_min_ : 0),
               (unsigned) (this->hand_n_ ? this->hand_sum_ / this->hand_n_ : 0), (unsigned) this->hand_max_,
               (unsigned) this->same_n_, (unsigned) this->stale_, (unsigned) h, (unsigned) this->min_heap_,
               (unsigned) turn_(), (int) this->tcp_->is_connected());
    }
  }

 protected:
  static uint32_t drain_(uart::UARTComponent *u) {
    uint32_t n = 0;
    uint8_t b;
    while (u->available() && u->read_byte(&b))
      n++;
    return n;
  }
  static uint32_t free_heap_() {
    return RAMAllocator<uint8_t>(RAMAllocator<uint8_t>::ALLOC_INTERNAL).get_free_heap_size();
  }
  uint16_t turn_() {
#ifdef TCPB_TURNS
    return this->tcp_->turn();
#else
    return 0;
#endif
  }
  void hold_() {
#ifdef TCPB_TURNS
    this->tcp_->hold_turn();
#endif
  }
  void release_() {
#ifdef TCPB_TURNS
    // Name the bytes missing from a next request already started in the buffer, or the turn ends inside it
    this->tcp_->release_turn((6 - this->tcp_->available() % 6) % 6);
#endif
  }

  void bridge_(uint32_t now) {
    if (this->state_ == 0) {
      uint8_t b;
      // A reply that came after its timeout must not reach the next request
      this->stale_ += drain_(this->dev_);
      while (this->tcp_->available()) {
        if (this->rq_len_ > 0 && turn_() != this->rq_turn_) {
          this->pdrop_++;
          this->rq_len_ = 0;
        }
        if (!this->tcp_->read_byte(&b))
          break;
        if (this->rq_len_ == 0) {
          if (b != 'Q' && b != 'C') {
            this->junk_++;
            continue;
          }
          this->rq_turn_ = turn_();
          this->rq_start_ = now;
        }
        this->rq_[this->rq_len_++] = b;
        if (this->rq_len_ < 6)
          continue;
        this->rq_len_ = 0;
        // A frame put together after a partial drop must not reset the stats or reboot
        if (xor_bytes(this->rq_, 5) != this->rq_[5]) {
          this->junk_++;
          continue;
        }
        if (this->last_release_ != 0) {
          uint32_t gap = this->rq_start_ - this->last_release_;
          if (this->rq_turn_ != this->last_turn_) {
            this->hand_n_++;
            this->hand_sum_ += gap;
            if (gap < this->hand_min_)
              this->hand_min_ = gap;
            if (gap > this->hand_max_)
              this->hand_max_ = gap;
          } else {
            this->same_n_++;
          }
        }
        if (this->rq_[0] == 'C') {
          this->command_(now);
          return;
        }
        this->flags_ = this->rq_[4];
        if (!(this->flags_ & 0x10))
          hold_();
        this->dev_->write_array(this->rq_, 6);
        uint8_t n = this->flags_ & 3;
        this->expect_ = (n == 0 ? 1 : n) * 6;
        this->got_ = 0;
        this->t0_ = now;
        this->state_ = 1;
        return;
      }
      return;
    }
    if (this->state_ == 1) {
      uint8_t buf[32];
      size_t avail;
      while ((avail = this->dev_->available()) > 0) {
        size_t n = std::min<size_t>(avail, sizeof(buf));
        n = std::min<size_t>(n, this->expect_ - this->got_);
        if (!this->dev_->read_array(buf, n)) {
          this->rbad_++;
          break;
        }
        // The asker's session ended (it closed): its late reply must not reach the next client.
        if (turn_() != this->rq_turn_) {
          this->stale_ += n;
        } else {
          this->tcp_->write_array(buf, n);
        }
        this->got_ += n;
        if (this->got_ >= this->expect_) {
          if (this->flags_ & 0x20) {
            this->state_ = 2;
            this->t0_ = now;
            return;
          }
          this->finish_(now);
          return;
        }
      }
      if (now - this->t0_ > 2000) {
        this->timeouts_++;
        ESP_LOGW(BTAG, "reply timeout id=%u got=%u/%u", this->rq_[1], (unsigned) this->got_, (unsigned) this->expect_);
        this->finish_(now);
      }
      return;
    }
    if (this->state_ == 3 && now - this->t0_ >= 10000) {
      uint8_t r[6] = {'c', this->rq_[1], this->rq_[2], this->rq_[3], 3, 0};
      r[5] = xor_bytes(r, 5);
      if (turn_() != this->rq_turn_) {
        this->stale_ += sizeof(r);
      } else {
        this->tcp_->write_array(r, 6);
      }
      ESP_LOGI(BTAG, "LONGHOLD end turn=%u", (unsigned) turn_());
      this->finish_(now);
      return;
    }
    if (this->state_ == 2 && now - this->t0_ >= 300) {
      this->finish_(now);
    }
  }

  void finish_(uint32_t now) {
    // the asker may have closed and another client taken the turn: do not end that one
    if (!(this->flags_ & 0x10) && turn_() == this->rq_turn_)
      release_();
    this->last_release_ = now;
    this->last_turn_ = this->rq_turn_;
    this->state_ = 0;
    this->done_++;
  }

  void command_(uint32_t now) {
    this->cmds_++;
    uint8_t res = 0;
    if (this->rq_[4] == 3) {
      // Hold the turn for 10 s with no traffic, then answer.
      hold_();
      this->flags_ = 0;
      this->state_ = 3;
      this->t0_ = now;
      ESP_LOGI(BTAG, "LONGHOLD start turn=%u", (unsigned) turn_());
      return;
    }
    if (this->rq_[4] == 4) {
      // Stop reading the tcp_uart and reboot in 3 s: on_shutdown() closes a link with unread bytes.
      this->state_ = 4;
      this->reboot_at_ = now + 3000;
      ESP_LOGI(BTAG, "STOPREAD, reboot in 3 s");
      return;
    }
    if (this->rq_[4] == 2) {
      this->done_ = this->timeouts_ = this->pdrop_ = this->junk_ = this->rbad_ = this->stale_ = this->cmds_ = 0;
      this->hand_n_ = this->hand_sum_ = this->hand_max_ = this->same_n_ = 0;
      this->hand_min_ = UINT32_MAX;
      this->min_heap_ = free_heap_();
      ESP_LOGI(BTAG, "RESET stats");
      res = 2;
    }
#ifdef USE_ESP32
    if (this->rq_[4] == 1 && this->rogue_fd_ < 0 && this->self_port_ != 0) {
      int fd = lwip_socket(AF_INET, SOCK_STREAM, 0);
      if (fd >= 0) {
        struct sockaddr_in sa{};
        sa.sin_family = AF_INET;
        sa.sin_port = htons(this->self_port_);
        sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        int fl = lwip_fcntl(fd, F_GETFL, 0);
        bool ok = fl >= 0 && lwip_fcntl(fd, F_SETFL, fl | O_NONBLOCK) >= 0;
        // a local failure must not reach rogue_(), which would log it as "closed by server"
        ok = ok && (lwip_connect(fd, (struct sockaddr *) &sa, sizeof(sa)) == 0 || errno == EINPROGRESS);
        if (!ok) {
          ESP_LOGW(BTAG, "ROGUE self-connect failed locally errno=%d", errno);
          lwip_close(fd);
        } else {
          this->rogue_fd_ = fd;
          this->rogue_t0_ = now;
          this->rogue_result_ = 0;
          res = 1;
          ESP_LOGI(BTAG, "ROGUE self-connect started fd=%d", fd);
        }
      } else {
        ESP_LOGW(BTAG, "ROGUE socket() failed errno=%d", errno);
      }
    } else if (this->rq_[4] == 1) {
      ESP_LOGW(BTAG, "ROGUE skipped: a probe is still open or there is no self port");
    }
    if (this->rq_[4] == 6)
      res = this->rogue_result_;
#endif
    uint8_t r[6] = {'c', this->rq_[1], this->rq_[2], this->rq_[3], res, 0};
    r[5] = xor_bytes(r, 5);
    this->tcp_->write_array(r, 6);
    this->last_release_ = now;
    this->last_turn_ = this->rq_turn_;
  }

#ifdef USE_ESP32
  void rogue_(uint32_t now) {
    if (this->rogue_fd_ < 0)
      return;
    char b[8];
    int r = lwip_recv(this->rogue_fd_, b, sizeof(b), 0);
    const int e = r < 0 ? errno : 0;
    if (r == 0 || (r < 0 && e != EWOULDBLOCK && e != EAGAIN && e != EINPROGRESS)) {
      // only a FIN is a rejection: the listener closes a rejected connection cleanly, and lwIP reports a refused
      // connect as ECONNRESET
      const bool closed = r == 0;
      this->rogue_result_ = closed ? 1 : 2;
      ESP_LOGI(BTAG, "ROGUE %s after %ums (r=%d errno=%d)",
               closed ? LOG_STR_LITERAL("closed by server") : LOG_STR_LITERAL("connect failed"),
               (unsigned) (now - this->rogue_t0_), r, e);
      lwip_close(this->rogue_fd_);
      this->rogue_fd_ = -1;
      return;
    }
    if (now - this->rogue_t0_ > 3000) {
      ESP_LOGI(BTAG, "ROGUE still open after 3 s, closing it");
      this->rogue_result_ = 2;
      lwip_close(this->rogue_fd_);
      this->rogue_fd_ = -1;
    }
  }
#endif

  void responder_(uint32_t now) {
    uint8_t b;
    while (this->resp_->available()) {
      if (!this->resp_->read_byte(&b))
        break;
      if (this->rl_ > 0 && now - this->rt_ > 50)
        this->rl_ = 0;
      if (this->rl_ == 0) {
        if (b != 'Q') {
          this->rbad_++;
          continue;
        }
        this->rt_ = now;
      }
      this->rb_[this->rl_++] = b;
      if (this->rl_ < 6)
        continue;
      this->rl_ = 0;
      if (xor_bytes(this->rb_, 5) != this->rb_[5]) {
        this->rbad_++;
        continue;
      }
      this->pn_ = this->rb_[4] & 3;
      if (this->pn_ == 0)
        this->pn_ = 1;
      static const uint16_t GAPS[4] = {5, 50, 250, 400};
      this->pgap_ = GAPS[(this->rb_[4] >> 2) & 3];
      this->pk_ = 1;
      this->pid_ = this->rb_[1];
      this->psh_ = this->rb_[2];
      this->psl_ = this->rb_[3];
      this->pnext_ = now + 5;
      this->pactive_ = true;
    }
    if (this->pactive_ && (int32_t) (now - this->pnext_) >= 0) {
      uint8_t r[6] = {'A', this->pid_, this->psh_, this->psl_, this->pk_, 0};
      r[5] = xor_bytes(r, 5);
      this->resp_->write_array(r, 6);
      if (++this->pk_ > this->pn_)
        this->pactive_ = false;
      else
        this->pnext_ = now + this->pgap_;
    }
  }

  tcp_uart::TcpUart *tcp_{nullptr};
  uart::UARTComponent *dev_{nullptr};
  uart::UARTComponent *resp_{nullptr};
  MemUart mem_a_;
  MemUart mem_b_;
  HighFrequencyLoopRequester hf_;
  uint16_t self_port_{0};
  // bridge
  uint8_t state_{0};
  uint8_t rq_[6]{};
  uint8_t rq_len_{0};
  uint16_t rq_turn_{0};
  uint16_t last_turn_{0};
  uint8_t flags_{0};
  uint32_t rq_start_{0};
  uint32_t last_release_{0};
  uint32_t t0_{0};
  size_t expect_{0};
  size_t got_{0};
  uint32_t done_{0}, timeouts_{0}, pdrop_{0}, junk_{0}, rbad_{0}, cmds_{0};
  uint32_t hand_n_{0}, hand_sum_{0}, hand_min_{UINT32_MAX}, hand_max_{0}, same_n_{0};
  uint32_t last_stat_{0};
  uint32_t reboot_at_{0};
  uint32_t stale_{0};
  uint32_t min_heap_{0};
  // responder
  uint8_t rb_[6]{};
  uint8_t rl_{0};
  uint32_t rt_{0};
  bool pactive_{false};
  uint8_t pn_{0}, pk_{0}, pid_{0}, psh_{0}, psl_{0};
  uint16_t pgap_{5};
  uint32_t pnext_{0};
#ifdef USE_ESP32
  int rogue_fd_{-1};
  uint32_t rogue_t0_{0};
  uint8_t rogue_result_{0};
#endif
};

}  // namespace esphome::tcpbridge
