#pragma once

#include "esphome/components/uart/uart_component.h"
#include "esphome/components/uart/uart_virtual.h"
#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#include <cstddef>
#include <cstdint>

namespace esphome::uart {

/// One direction of a bridge, a block at a time. A virtual source pushes blocks to on_block(); any other is read in
/// poll() until it has been quiet for a frame gap or a block is full.
class UARTBridgePipe final : public UARTSink {
 public:
  /// A line, a virtual UART that pushes its blocks to the pipe, or any other UART.
  enum class EndKind : uint8_t { END_KIND_OTHER, END_KIND_WIRE, END_KIND_PUSHED };
  static constexpr uint32_t DROP_LOG_INTERVAL_MS = 5000;
  // A destination without room is tried again once half of what the last write queued, at most this many characters,
  // or the rest of the block, has gone out. A small FIFO (16 bytes on the ESP32 LP UART) never empties before that.
  static constexpr uint8_t MAX_ROOM_WAIT_CHARS = 32;

  /// buf holds BLOCK_SIZE bytes; nullptr when both ends are virtual, as on_block() then writes straight through.
  UARTBridgePipe(UARTComponent *from, UARTComponent *to, uint8_t *buf) : from_(from), to_(to), buf_(buf) {}

#ifdef USE_UART_RX_SINK
  template<size_t N> void set_from_virtual(VirtualUARTComponent<N> *from) {
    from->set_rx_sink(this);
    this->from_kind_ = EndKind::END_KIND_PUSHED;
  }
#endif
  void set_from_kind(EndKind kind) { this->from_kind_ = kind; }
  void set_to_kind(EndKind kind) { this->to_kind_ = kind; }
  void setup();
  /// One pass; clock() gives the time in microseconds. True while the pipe holds bytes.
  template<typename Clock> bool poll(Clock clock) {
    if (this->len_ == 0 && !this->cut_ && (this->from_pushes() || this->from_->available() == 0)) {
      this->fast_.stop();
      return false;
    }
    this->send_(clock());
    // Read the clock again: a blocking write can take most of the block's wire time.
    return this->receive_(clock());
  }
  bool needs_loop() const { return !this->from_pushes() || this->to_kind_ != EndKind::END_KIND_PUSHED; }
  bool from_pushes() const { return this->from_kind_ == EndKind::END_KIND_PUSHED; }
  uint32_t frame_gap_us() const { return this->gap_us_; }

  void on_block(const uint8_t *data, size_t len) override;
  void on_dropped(size_t len, const LogString *why) override { this->drop_(len, why); }

 protected:
  void send_(uint32_t now_us);
  bool paced_() const;
  size_t paced_room_(uint32_t now_us) const;
  bool receive_(uint32_t now_us);
  // How long the source must stay quiet after the newest byte for the frame to end.
  uint32_t rx_gap_us_() const { return this->batched_ ? this->batch_us_ : this->gap_us_; }
  bool close_pass_(uint32_t since_pass_us) const;
  // How long the block waits for the destination line before it may start.
  uint32_t line_wait_us_(uint32_t now_us) const;
  void watch_after_cut_(uint32_t now_us);
  void wake_after_(uint32_t now_us, uint32_t wait_us);
  void collect_(uint32_t now_us);
  void clear_();
  void drop_(size_t len, const LogString *why);
  void read_failed_();

  UARTComponent *from_;
  UARTComponent *to_;
  // buf_[0, len_): the block going out (block_len_, sent_ written), then at most one pushed block behind it.
  uint8_t *const buf_;
  uint32_t last_rx_us_{0};
  // When collect_() last looked at the source, or watch_after_cut_() found it empty.
  uint32_t last_pass_us_{0};
  uint32_t gap_us_{0};
  uint32_t batch_us_{0};
  // Wire time of one destination character in 1/16 us, rounded down; 0 when it has no baud rate.
  uint32_t to_char_us16_{0};
  // 0 unless the destination is a line.
  uint32_t to_gap_us_{0};
  // The destination line is busy for tx_busy_us_ from tx_start_us_.
  uint32_t tx_start_us_{0};
  uint32_t tx_busy_us_{0};
  uint32_t progress_us_{0};
  // When the last paced write returned; what the line sent since then fits again.
  uint32_t last_write_end_us_{0};
  // When the armed wake timer runs the pending send; 0 while none is armed.
  uint32_t wake_at_us_{0};
  RateLimiter<DROP_LOG_INTERVAL_MS> drop_log_;
  // Holds back the warning for a failed source read; those bytes are not counted as dropped.
  RateLimiter<DROP_LOG_INTERVAL_MS> read_log_;
  // Bytes dropped while drop_log_ held the warning back.
  uint32_t unlogged_drops_{0};
  uint16_t len_{0};
  uint16_t block_len_{0};
  uint16_t sent_{0};
  uint16_t batch_bytes_{0};
  HighFrequencyLoopRequester fast_;
  EndKind from_kind_{EndKind::END_KIND_OTHER};
  EndKind to_kind_{EndKind::END_KIND_OTHER};
  // Characters a send without room waits for, from the last write.
  uint8_t room_wait_chars_{MAX_ROOM_WAIT_CHARS};
  // The destination is a line that cannot report its room.
  bool to_unknown_room_{false};
  // The last read was a full driver batch; more may still be in the FIFO.
  bool batched_{false};
  // The last read stopped at the end of the block with more of its batch still in the driver.
  bool batch_split_{false};
  // last_rx_us_ is the pass before the read, up to an eighth of the gap before the newest byte came in.
  bool rx_early_{false};
  bool stalled_{false};
  // send_() made a paced write; receive_() takes its clock as the time the write returned.
  bool paced_write_{false};
  // The block going out starts a frame; the last polled block was cut at BLOCK_SIZE and no frame gap has followed.
  bool new_frame_{true};
  bool cut_{false};
};

/// Copies bytes both ways between two UARTs, a block at a time.
class UARTBridge final : public Component {
 public:
  /// a_buf and b_buf are the block buffers of the pipes from A and from B, see UARTBridgePipe.
  UARTBridge(UARTComponent *a, UARTComponent *b, uint8_t *a_buf, uint8_t *b_buf)
      : pipes_{{a, b, a_buf}, {b, a, b_buf}} {}

  // end is 0 for A, 1 for B; pipes_[end] carries the bytes that end receives.
#ifdef USE_UART_RX_SINK
  template<size_t N> void set_virtual(uint8_t end, VirtualUARTComponent<N> *uart) {
    this->pipes_[end].set_from_virtual(uart);
    this->pipes_[end ^ 1].set_to_kind(UARTBridgePipe::EndKind::END_KIND_PUSHED);
  }
#endif
  void set_wire(uint8_t end) {
    this->pipes_[end].set_from_kind(UARTBridgePipe::EndKind::END_KIND_WIRE);
    this->pipes_[end ^ 1].set_to_kind(UARTBridgePipe::EndKind::END_KIND_WIRE);
  }

  void setup() override;
  void loop() override;
  void dump_config() override;

 protected:
  UARTBridgePipe pipes_[2];
};

}  // namespace esphome::uart
