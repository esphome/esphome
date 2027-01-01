#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace esphome::i2s_audio {

/// @brief Lets the speaker task stop on its idle timeout without dropping audio that play() is adding.
/// Every write runs between begin_write() and end_write(); the task closes only when no write is running and
/// nothing is buffered, so a write either lands before the close and keeps the task running, or is refused.
class WriteGate final {
 public:
  /// @brief Speaker task: accept writes, once its ring buffer exists.
  void open() { this->open_.store(1); }
  /// @brief Speaker task: refuse writes from now on.
  void close() { this->open_.store(0); }

  /// @brief Writer: whether the write may go ahead. If true, call end_write() after it with the same mark.
  bool begin_write(uint32_t &mark) {
    this->writers_.fetch_add(1);
    if (this->open_.load() != 0) {
      mark = this->marks_.load();
      return true;
    }
    this->writers_.fetch_sub(1);
    return false;
  }
  /// @brief Writer: the write is over. Only audio stored by a write that began after the latest mark() counts as
  /// new; a write already running at the stop is old audio.
  void end_write(size_t bytes_written, uint32_t mark) {
    // Counted before the writer leaves, so a check that sees no writer also sees the count
    if (bytes_written > 0) {
      const uint32_t tag = mark << BYTES_BITS;
      uint32_t current = this->since_mark_.load();
      while ((current & ~BYTES_MASK) == tag) {
        const uint32_t room = BYTES_MASK - (current & BYTES_MASK);
        const uint32_t added = bytes_written < room ? bytes_written : room;
        if (this->since_mark_.compare_exchange_weak(current, current + added))
          break;
      }
    }
    this->writers_.fetch_sub(1);
  }

  /// @brief Stopper: from now on only writes that begin after this call count as new audio. One stopper only.
  void mark() {
    const uint32_t next = this->marks_.load() + 1;
    // Tagged before writers can see the new mark, so every write that begins after it is counted
    this->since_mark_.store(next << BYTES_BITS);
    this->marks_.store(next);
  }
  /// @brief Speaker task: closes, and reports whether no write is running, so the buffer is stable.
  bool close_when_no_writer() {
    this->close();
    return this->writers_.load() == 0;
  }
  /// @brief Bytes stored by writes that began after mark(), saturating; they sit behind the audio held at the mark.
  size_t bytes_since_mark() const { return this->since_mark_.load() & BYTES_MASK; }
  /// @brief Speaker task, after mark(): closes, and stays closed while a write runs, so a writer calling again
  /// cannot keep it open. Reopens only if a write stored audio since mark(); the audio buffered at the mark may
  /// be dropped.
  /// @return Whether it closed for good; false while a write runs (call again) or after it reopened
  bool close_unless_written_since_mark() {
    this->close();
    if (this->writers_.load() != 0) {
      return false;
    }
    if (!this->written_since_mark()) {
      return true;
    }
    this->open();
    return false;
  }
  /// @brief Speaker task: if a write stored audio since mark(), opens the gate, so new audio cancels the stop even
  /// when close_unless_written_since_mark() left it closed for a running write.
  /// @return Whether a write stored audio since mark()
  bool reopen_if_written_since_mark() {
    if (!this->written_since_mark()) {
      return false;
    }
    this->open();
    return true;
  }
  /// @brief Whether a write that began after mark() stored audio; a write still running is not counted yet.
  bool written_since_mark() const { return this->bytes_since_mark() != 0; }
  /// @brief Speaker task: closes unless a write is running or has_data() is true.
  /// @return Whether the gate closed
  template<typename F> bool close_if_drained(F &&has_data) {
    this->close();
    // Checked after the close: a write that started before it is counted, one that ended left its data behind
    if (this->writers_.load() == 0 && !has_data()) {
      return true;
    }
    this->open();
    return false;
  }

 private:
  // The low 24 bits count bytes, the high 8 bits hold the mark they belong to; a write would have to run
  // across 256 stops to be miscounted
  static constexpr uint32_t BYTES_BITS = 24;
  static constexpr uint32_t BYTES_MASK = (1U << BYTES_BITS) - 1;
  // 32 bit: native atomics on every ESP32
  std::atomic<uint32_t> marks_{0};
  std::atomic<uint32_t> since_mark_{0};
  std::atomic<uint8_t> writers_{0};
  // A byte, not bool: GCC on Xtensa calls out for an atomic<bool> load
  std::atomic<uint8_t> open_{0};
};

}  // namespace esphome::i2s_audio
