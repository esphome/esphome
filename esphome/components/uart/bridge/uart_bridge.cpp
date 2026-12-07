#include "uart_bridge.h"

#include "esphome/core/application.h"

#include <algorithm>
#include <cinttypes>
#include <cstring>

namespace esphome::uart {

ESPHOME_LOG_TAG(TAG, "uart.bridge");

static constexpr uint32_t US_PER_SEC = 1000000;
// A frame ends after 3.5 quiet characters (in half characters here), at least 1750 us.
static constexpr uint32_t FRAME_GAP_HALF_CHARS = 7;
static constexpr uint32_t MIN_FRAME_GAP_US = 1750;
// For a UART that hands over bytes in chunks.
static constexpr uint32_t CHUNKED_FRAME_GAP_US = 50000;
static constexpr uint32_t STALL_DROP_US = 1000000;
static constexpr uint32_t DROP_LOG_INTERVAL_MS = 5000;
// Closer to a deadline than this, or while a FIFO is fed, the loop runs at full speed.
static constexpr uint32_t FAST_WAIT_US = 20000;
// While passes follow closely, collect_() tests the frame end before reading and times the newest byte from the
// previous pass: a frame ends after more than 3/4 of the gap less one character (over 1.5 characters).
static constexpr uint32_t CLOSE_PASS_GAP_PARTS = 4;
static constexpr uint32_t EARLY_RX_GAP_PARTS = 8;

static uint32_t bits_per_char(UARTComponent *uart) {
  // 0 means never set: 8N1.
  const uint32_t data_bits = uart->get_data_bits() != 0 ? uart->get_data_bits() : 8;
  const uint32_t stop_bits = uart->get_stop_bits() != 0 ? uart->get_stop_bits() : 1;
  return 1 + data_bits + (uart->get_parity() == UART_CONFIG_PARITY_NONE ? 0 : 1) + stop_bits;
}

// Wire time of one character in us, rounded up; 0 when the UART has no baud rate.
static uint32_t char_time_us(UARTComponent *uart) {
  const uint32_t baud = uart->get_baud_rate();
  return baud == 0 ? 0 : (bits_per_char(uart) * US_PER_SEC + baud - 1) / baud;
}

static uint32_t gap_after(uint32_t char_us) {
  return std::max(MIN_FRAME_GAP_US, (char_us * FRAME_GAP_HALF_CHARS + 1) / 2);
}

static uint32_t remaining(uint32_t elapsed, uint32_t total) { return elapsed < total ? total - elapsed : 0; }

void UARTBridgePipe::setup() {
  if (!this->from_pushes_) {
    const uint32_t char_us = char_time_us(this->from_);
    if (!this->from_wire_ || char_us == 0) {
      this->gap_us_ = CHUNKED_FRAME_GAP_US;
    } else {
      this->gap_us_ = gap_after(char_us);
      // After a full driver batch, the rest can take up to rx_timeout characters longer to show up.
      const size_t threshold = this->from_->get_rx_full_threshold();
      if (threshold != UARTComponent::RX_FULL_THRESHOLD_UNSET) {
        this->batch_bytes_ = static_cast<uint16_t>(threshold);
        this->batch_us_ =
            static_cast<uint32_t>(threshold + 1 + this->from_->get_rx_timeout()) * char_us + this->gap_us_;
      }
    }
  }
  const uint32_t to_char_us = char_time_us(this->to_);
  if (this->to_wire_ && to_char_us != 0) {
    this->to_baud_ = this->to_->get_baud_rate();
    this->to_bits_ = static_cast<uint8_t>(bits_per_char(this->to_));
    this->to_gap_us_ = gap_after(to_char_us);
  }
}

void UARTBridgePipe::send_(uint32_t now_us) {
  if (this->block_len_ == 0) {
    return;
  }
  if (!this->to_->is_connected()) {
    this->drop_(this->len_, LOG_STR("Destination not connected"));
    this->clear_();
    return;
  }
  if (this->sent_ == 0 && this->new_frame_ && now_us - this->tx_start_us_ < this->tx_busy_us_ + this->to_gap_us_) {
    return;
  }
  size_t n = this->block_len_ - this->sent_;
  const bool paced = this->paced_();
  if (paced) {
    n = std::min(n, this->paced_room_(now_us));
  } else if (!this->to_virtual_) {
    // A UART that cannot report its room (SIZE_MAX) takes the whole block in one blocking write.
    n = std::min(n, this->to_->available_for_write());
  }
  if (n == 0) {
    this->stalled_ = now_us - this->progress_us_ >= FAST_WAIT_US;
    return;
  }
  this->to_->write_array(this->buf_ + this->sent_, n);
  this->paced_write_ = paced;
  if (now_us - this->tx_start_us_ >= this->tx_busy_us_) {
    this->tx_start_us_ = now_us;
    this->tx_busy_us_ = 0;
  }
  if (this->to_baud_ != 0) {
    this->tx_busy_us_ += (static_cast<uint32_t>(n) * this->to_bits_ * US_PER_SEC + this->to_baud_ - 1) / this->to_baud_;
  }
  this->sent_ += static_cast<uint16_t>(n);
  this->progress_us_ = now_us;
  this->stalled_ = false;
  if (this->sent_ < this->block_len_) {
    return;
  }
  this->len_ -= this->block_len_;
  std::memmove(this->buf_, this->buf_ + this->block_len_, this->len_);
  this->block_len_ = this->len_;
  this->sent_ = 0;
}

bool UARTBridgePipe::paced_() {
#ifdef USE_ESP8266
  // There the only UART that cannot report its room is software serial. It has no TX FIFO, so a pause between two
  // writes would be one on the line.
  return false;
#else
  // A line that cannot report its room gets the blocks of a stream, cut at BLOCK_SIZE, at the line rate, so the loop
  // and the other direction run in between. A shorter frame, and every pushed block, keeps its one write.
  return this->to_baud_ != 0 && (this->cut_ || !this->new_frame_) && this->to_->available_for_write() == SIZE_MAX;
#endif
}

// What the line sent since the last paced write returned, rounded up, so its FIFO stays full: at least one byte, at
// most one loop interval of line time. paced_write_room() counts whole ms and rounds down: too coarse for close passes.
size_t UARTBridgePipe::paced_room_(uint32_t now_us) const {
  const uint64_t span_us = std::min<uint64_t>(now_us - this->last_write_end_us_, App.get_loop_interval() * 1000ULL);
  const uint64_t char_bits_us = static_cast<uint64_t>(this->to_bits_) * US_PER_SEC;
  return static_cast<size_t>(std::max<uint64_t>(1, (span_us * this->to_baud_ + char_bits_us - 1) / char_bits_us));
}

bool UARTBridgePipe::receive_(uint32_t now_us) {
  if (this->paced_write_) {
    // The clock read after a paced write: the time it returned.
    this->last_write_end_us_ = now_us;
    this->paced_write_ = false;
  }
  if (this->cut_ && this->len_ == this->block_len_) {
    this->watch_after_cut_(now_us);
  }
  if (!this->from_pushes_ && this->block_len_ == 0) {
    this->collect_(now_us);
  }
  if (this->stalled_ && now_us - this->progress_us_ >= STALL_DROP_US) {
    this->drop_(this->len_, LOG_STR("Destination stalled"));
    this->clear_();
  }
  const bool busy = this->len_ != 0;
  uint32_t wait = 0;
  if (this->block_len_ == 0) {
    wait = remaining(now_us - this->last_rx_us_, this->batched_ ? this->batch_us_ : this->gap_us_);
  } else if (this->sent_ == 0 && this->new_frame_) {
    wait = remaining(now_us - this->tx_start_us_, this->tx_busy_us_ + this->to_gap_us_);
  }
  if ((busy || this->cut_) && !this->stalled_ && wait < FAST_WAIT_US) {
    this->fast_.start();
  } else {
    this->fast_.stop();
  }
  return busy;
}

// After a block cut at BLOCK_SIZE, until the next one is collected: if the source stays quiet for a frame gap past the
// cut block's last byte, the frame ended with it, and the next block starts a frame.
void UARTBridgePipe::watch_after_cut_(uint32_t now_us) {
  const uint32_t since_pass_us = now_us - this->last_pass_us_;
  const bool empty = this->from_->available() == 0;
  if (empty) {
    this->last_pass_us_ = now_us;
  }
  // As in collect_(): bytes found while passes follow closely came after the last look that found the source empty.
  const bool close = since_pass_us < this->gap_us_ / (this->rx_early_ ? EARLY_RX_GAP_PARTS : CLOSE_PASS_GAP_PARTS);
  if ((empty || close) && now_us - this->last_rx_us_ >= (this->batched_ ? this->batch_us_ : this->gap_us_)) {
    this->cut_ = false;
  }
}

void UARTBridgePipe::collect_(uint32_t now_us) {
  if (!this->to_->is_connected()) {
    // Read and drop, so a later connection does not get stale bytes.
    size_t dropped = this->len_;
    for (size_t have = this->from_->available(); have != 0;) {
      const size_t n = std::min(have, BLOCK_SIZE);
      if (!this->from_->read_array(this->buf_, n)) {
        break;
      }
      dropped += n;
      have -= n;
    }
    this->len_ = 0;
    if (dropped != 0) {
      this->drop_(dropped, LOG_STR("Destination not connected"));
    }
    return;
  }
  const auto frame_ended = [this, now_us] {
    return this->len_ == BLOCK_SIZE ||
           (this->len_ != 0 && now_us - this->last_rx_us_ >= (this->batched_ ? this->batch_us_ : this->gap_us_));
  };
  // While passes follow closely, test the frame end first so the next frame stays in the driver; after a longer
  // pass the waiting bytes may still belong to this frame.
  const uint32_t prev_pass_us = this->last_pass_us_;
  this->last_pass_us_ = now_us;
  const uint32_t since_pass_us = now_us - prev_pass_us;
  const bool test_first = since_pass_us < this->gap_us_ / (this->rx_early_ ? EARLY_RX_GAP_PARTS : CLOSE_PASS_GAP_PARTS);
  if (!test_first || !frame_ended()) {
    const size_t have = this->from_->available();
    if (have != 0) {
      const size_t n = std::min(have, BLOCK_SIZE - this->len_);
      if (!this->from_->read_array(this->buf_ + this->len_, n)) {
        return;
      }
      // Timed from the previous pass, the frame end is found before the next frame can start. The first bytes of a
      // frame are timed from now: the line was not watched before them.
      this->rx_early_ = this->len_ != 0 && since_pass_us < this->gap_us_ / EARLY_RX_GAP_PARTS;
      this->last_rx_us_ = this->rx_early_ ? prev_pass_us : now_us;
      this->len_ += static_cast<uint16_t>(n);
      this->batched_ = this->batch_bytes_ != 0 && n >= this->batch_bytes_;
    }
    if (!frame_ended()) {
      return;
    }
  }
  this->block_len_ = this->len_;
  // The block after a cut one follows without a gap.
  this->new_frame_ = !this->cut_;
  this->cut_ = this->len_ == BLOCK_SIZE;
  this->progress_us_ = now_us;
  // A paced block leaves from the next pass, which reads the clock again after each write.
  if (!this->paced_()) {
    this->send_(now_us);
  }
}

void UARTBridgePipe::on_block(const uint8_t *data, size_t len) {
  if (this->to_virtual_) {
    if (!this->to_->is_connected()) {
      this->drop_(len, LOG_STR("Destination not connected"));
      return;
    }
    this->to_->write_array(data, len);
    return;
  }
  if (len > BLOCK_SIZE) {
    this->drop_(len, LOG_STR("Block over 256 bytes"));
    return;
  }
  if (this->len_ != this->block_len_ || this->len_ + len > BLOCK_SIZE) {
    this->drop_(len, LOG_STR("Destination busy"));
    return;
  }
  const uint32_t now_us = micros();
  std::memcpy(this->buf_ + this->len_, data, len);
  if (this->len_ == 0) {
    this->block_len_ = static_cast<uint16_t>(len);
    this->progress_us_ = now_us;
  }
  this->len_ += static_cast<uint16_t>(len);
  this->send_(now_us);
  this->receive_(now_us);
}

void UARTBridgePipe::clear_() {
  this->len_ = 0;
  this->block_len_ = 0;
  this->sent_ = 0;
  this->stalled_ = false;
}

void UARTBridgePipe::drop_(size_t len, const LogString *why) {
  const uint32_t now = App.get_loop_component_start_time();
  if (this->drop_log_ms_ != 0 && now - this->drop_log_ms_ < DROP_LOG_INTERVAL_MS) {
    return;
  }
  // A zero stamp would read as "never logged".
  this->drop_log_ms_ = now == 0 ? 1 : now;
  ESP_LOGW(TAG, "%s, dropped %zu bytes", LOG_STR_ARG(why), len);
}

void UARTBridge::setup() {
  this->a_to_b_.setup();
  this->b_to_a_.setup();
  if (!this->a_to_b_.needs_loop() && !this->b_to_a_.needs_loop()) {
    this->disable_loop();
  }
}

void UARTBridge::loop() {
  this->a_to_b_.poll();
  this->b_to_a_.poll();
}

void UARTBridge::dump_config() {
  ESP_LOGCONFIG(TAG,
                "UART Bridge:\n"
                "  A: %s, frame gap %" PRIu32 " us\n"
                "  B: %s, frame gap %" PRIu32 " us",
                this->a_to_b_.from_pushes() ? LOG_STR_LITERAL("virtual") : LOG_STR_LITERAL("polled"),
                this->a_to_b_.frame_gap_us(),
                this->b_to_a_.from_pushes() ? LOG_STR_LITERAL("virtual") : LOG_STR_LITERAL("polled"),
                this->b_to_a_.frame_gap_us());
}

}  // namespace esphome::uart
