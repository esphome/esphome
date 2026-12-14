#include "uart_bridge.h"

#include "esphome/core/application.h"

#include <algorithm>
#include <cinttypes>
#include <cstring>

namespace esphome::uart {

ESPHOME_LOG_TAG(TAG, "uart.bridge");

// A frame ends after 3.5 quiet characters (in half characters here), at least 1750 us.
static constexpr uint32_t FRAME_GAP_HALF_CHARS = 7;
static constexpr uint32_t MIN_FRAME_GAP_US = 1750;
// For a UART that hands over bytes in chunks.
static constexpr uint32_t CHUNKED_FRAME_GAP_US = 50000;
static constexpr uint32_t STALL_DROP_US = 1000000;
// While a frame comes in and its gap ends within this, the loop runs at full speed. A destination that took nothing for
// this long is stalled.
static constexpr uint32_t FAST_WAIT_US = 20000;
// While passes follow closely, collect_() tests the frame end before reading and times the newest byte from the
// previous pass: a frame ends after more than 3/4 of the gap less one character (over 1.5 characters).
static constexpr uint32_t CLOSE_PASS_GAP_PARTS = 4;
static constexpr uint32_t EARLY_RX_GAP_PARTS = 8;
// A destination without room is tried again once this many characters, or the rest of the block, have room.
static constexpr size_t ROOM_WAIT_CHARS = 32;

static uint32_t gap_after(uint32_t char_us) {
  return std::max(MIN_FRAME_GAP_US, (char_us * FRAME_GAP_HALF_CHARS + 1) / 2);
}

static uint32_t remaining(uint32_t elapsed, uint32_t total) { return elapsed < total ? total - elapsed : 0; }

// Wire time of one character rounded up, so a gap never ends early; 0 when the UART has no baud rate.
static uint32_t char_time_us(const UARTComponent *uart) {
  return uart->get_baud_rate() == 0 ? 0 : uart->wire_time_us(1) + 1;
}

void UARTBridgePipe::setup() {
  if (!this->from_pushes()) {
    const uint32_t char_us = char_time_us(this->from_);
    if (this->from_kind_ != EndKind::END_KIND_WIRE || char_us == 0) {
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
  if (this->to_->get_baud_rate() != 0) {
    this->to_char_us_ = this->to_->wire_time_us(1);
    if (this->to_kind_ == EndKind::END_KIND_WIRE) {
      this->to_gap_us_ = gap_after(this->to_char_us_ + 1);
      this->to_unknown_room_ = this->to_->available_for_write() == SIZE_MAX;
    }
  }
}

void UARTBridgePipe::send_(uint32_t now_us) {
  if (this->block_len_ == 0) {
    return;
  }
  if (!this->to_->is_connected()) {
    this->drop_(this->len_ - this->sent_, LOG_STR("Destination not connected"));
    this->clear_();
    return;
  }
  if (this->line_wait_us_(now_us) != 0) {
    return;
  }
  size_t n = this->block_len_ - this->sent_;
  const bool paced = this->paced_();
  if (paced) {
    n = std::min(n, this->paced_room_(now_us));
  } else if (this->to_kind_ != EndKind::END_KIND_PUSHED) {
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
  if (this->to_gap_us_ != 0) {
    // Rounded up.
    this->tx_busy_us_ += this->to_->wire_time_us(n) + 1;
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

bool UARTBridgePipe::paced_() const {
#ifdef USE_ESP8266
  // There the only UART that cannot report its room is software serial. It has no TX FIFO, so a pause between two
  // writes would be one on the line.
  return false;
#else
  // A line that cannot report its room gets the blocks of a stream, cut at BLOCK_SIZE, at the line rate, so the loop
  // and the other direction run in between. A shorter frame, and every pushed block, keeps its one write.
  return this->to_unknown_room_ && (this->cut_ || !this->new_frame_);
#endif
}

// The bytes the line sent since the last paced write returned, rounded up: at least one, at most one loop interval.
size_t UARTBridgePipe::paced_room_(uint32_t now_us) const {
  const uint32_t span_us = std::min<uint32_t>(now_us - this->last_write_end_us_, App.get_loop_interval() * 1000U);
  // A character time rounded down, so the writes never fall behind the line.
  const uint32_t char_us = std::max<uint32_t>(1, this->to_char_us_);
  return std::max<uint32_t>(1, (span_us + char_us - 1) / char_us);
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
  if (!this->from_pushes() && this->block_len_ == 0) {
    this->collect_(now_us);
  }
  if (this->stalled_ && now_us - this->progress_us_ >= STALL_DROP_US) {
    this->drop_(this->len_ - this->sent_, LOG_STR("Destination stalled"));
    this->clear_();
  }
  const bool busy = this->len_ != 0;
  // Only passes closer than the frame gap tell a frame end from a steady stream, as some drivers give no byte times.
  // Bytes off a wire that came by themselves, not as a full driver batch, are watched for the whole gap: below about
  // 1750 baud it is longer than the slow loop, which would see the last byte too late to find the next frame's start.
  const bool fast = (this->cut_ || (busy && this->block_len_ == 0)) && !this->stalled_ &&
                    ((this->from_kind_ == EndKind::END_KIND_WIRE && !this->batched_) ||
                     remaining(now_us - this->last_rx_us_, this->rx_gap_us_()) < FAST_WAIT_US);
  this->fast_.set(fast);
  uint32_t wait_us = 0;
  if (!fast && this->block_len_ != 0 && !this->stalled_) {
    // The block waits for the line to be free, else for room for more of it. A paced write takes what the line sent,
    // so it waits one character.
    wait_us = this->line_wait_us_(now_us);
    if (wait_us == 0) {
      const size_t chars = this->paced_() ? 1 : std::min<size_t>(this->block_len_ - this->sent_, ROOM_WAIT_CHARS);
      wait_us = (this->to_char_us_ + 1) * static_cast<uint32_t>(chars);
    }
  }
  this->wake_after_(now_us, wait_us);
  return busy;
}

// Runs a pass when a send that waits may go on; 0 cancels. The fast loop does not run for these waits.
void UARTBridgePipe::wake_after_(uint32_t now_us, uint32_t wait_us) {
  if (wait_us == 0) {
    if (this->wake_at_us_ != 0) {
      App.scheduler.cancel_timeout(this);
      this->wake_at_us_ = 0;
    }
    return;
  }
  // 0 means no timer, so a deadline that lands on it is kept 1 us later; the delay below is unchanged.
  const uint32_t at_us = std::max<uint32_t>(1, now_us + wait_us);
  if (at_us == this->wake_at_us_) {
    return;
  }
  this->wake_at_us_ = at_us;
  // Rounded up to whole milliseconds. The scheduler counts whole milliseconds, so it can still run up to one early;
  // send_() checks the wait again and the next pass arms the rest.
  App.scheduler.set_timeout(this, (wait_us + 999) / 1000, [this]() {
    this->wake_at_us_ = 0;
    this->poll(micros);
  });
}

bool UARTBridgePipe::close_pass_(uint32_t since_pass_us) const {
  return since_pass_us < this->gap_us_ / (this->rx_early_ ? EARLY_RX_GAP_PARTS : CLOSE_PASS_GAP_PARTS);
}

uint32_t UARTBridgePipe::line_wait_us_(uint32_t now_us) const {
  if (this->sent_ != 0 || !this->new_frame_) {
    return 0;
  }
  return remaining(now_us - this->tx_start_us_, this->tx_busy_us_ + this->to_gap_us_);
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
  if ((empty || this->close_pass_(since_pass_us)) && now_us - this->last_rx_us_ >= this->rx_gap_us_()) {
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
        this->read_failed_();
        break;
      }
      dropped += n;
      have -= n;
    }
    this->len_ = 0;
    this->batch_split_ = false;
    if (dropped != 0) {
      this->drop_(dropped, LOG_STR("Destination not connected"));
    }
    return;
  }
  const auto frame_ended = [this, now_us] {
    return this->len_ == BLOCK_SIZE || (this->len_ != 0 && now_us - this->last_rx_us_ >= this->rx_gap_us_());
  };
  // While passes follow closely, test the frame end first so the next frame stays in the driver; after a longer
  // pass the waiting bytes may still belong to this frame.
  const uint32_t prev_pass_us = this->last_pass_us_;
  this->last_pass_us_ = now_us;
  const uint32_t since_pass_us = now_us - prev_pass_us;
  if (!this->close_pass_(since_pass_us) || !frame_ended()) {
    const size_t have = this->from_->available();
    if (have != 0) {
      const size_t n = std::min(have, BLOCK_SIZE - this->len_);
      if (!this->from_->read_array(this->buf_ + this->len_, n)) {
        this->read_failed_();
        return;
      }
      // Timed from the previous pass, the frame end is found before the next frame can start. The first bytes of a
      // frame are timed from now: the line was not watched before them.
      this->rx_early_ = this->len_ != 0 && since_pass_us < this->gap_us_ / EARLY_RX_GAP_PARTS;
      this->last_rx_us_ = this->rx_early_ ? prev_pass_us : now_us;
      this->len_ += static_cast<uint16_t>(n);
      // The driver hands over a full batch of exactly the threshold, so a frame of that size waits the batch time too.
      // What the block had no room for is read on a later pass and is still part of its batch.
      this->batched_ = this->batch_bytes_ != 0 && (have >= this->batch_bytes_ || this->batch_split_);
      this->batch_split_ = this->batched_ && n < have;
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
  if (this->to_kind_ == EndKind::END_KIND_PUSHED) {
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
  if (!this->drop_log_.allow(App.get_loop_component_start_time())) {
    this->unlogged_drops_ += len;
    return;
  }
  if (this->unlogged_drops_ == 0) {
    ESP_LOGW(TAG, "%s, dropped %zu bytes", LOG_STR_ARG(why), len);
    return;
  }
  ESP_LOGW(TAG, "%s, dropped %zu bytes (%" PRIu32 " more since the last warning)", LOG_STR_ARG(why), len,
           this->unlogged_drops_);
  this->unlogged_drops_ = 0;
}

// A failed read may have left the bytes in the driver, so none are counted as dropped; a later pass reads them again.
void UARTBridgePipe::read_failed_() {
  if (this->read_log_.allow(App.get_loop_component_start_time())) {
    ESP_LOGW(TAG, "Source read failed");
  }
}

void UARTBridge::setup() {
  bool needs_loop = false;
  for (auto &pipe : this->pipes_) {
    pipe.setup();
    needs_loop |= pipe.needs_loop();
  }
  if (!needs_loop) {
    this->disable_loop();
  }
}

void UARTBridge::loop() {
  for (auto &pipe : this->pipes_) {
    pipe.poll(micros);
  }
}

void UARTBridge::dump_config() {
  ESP_LOGCONFIG(TAG,
                "UART Bridge:\n"
                "  A: %s, frame gap %" PRIu32 " us\n"
                "  B: %s, frame gap %" PRIu32 " us",
                this->pipes_[0].from_pushes() ? LOG_STR_LITERAL("virtual") : LOG_STR_LITERAL("polled"),
                this->pipes_[0].frame_gap_us(),
                this->pipes_[1].from_pushes() ? LOG_STR_LITERAL("virtual") : LOG_STR_LITERAL("polled"),
                this->pipes_[1].frame_gap_us());
}

}  // namespace esphome::uart
