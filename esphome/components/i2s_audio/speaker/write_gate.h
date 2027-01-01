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

  /// @brief Writer: whether the write may go ahead. If true, call end_write() after it.
  bool begin_write() {
    this->writers_.fetch_add(1);
    if (this->open_.load() != 0) {
      return true;
    }
    this->writers_.fetch_sub(1);
    return false;
  }
  /// @brief Writer: the write is over; only one that stored audio counts for close_unless_written_since_mark().
  void end_write(size_t bytes_written) {
    // Counted before the writer leaves, so a check that sees no writer also sees the count
    if (bytes_written > 0) {
      this->written_.fetch_add(1);
    }
    this->writers_.fetch_sub(1);
  }

  /// @brief Stopper: remember how many writes stored audio, for close_unless_written_since_mark().
  void mark() { this->marked_.store(this->written_.load()); }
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
  /// @brief Whether a write stored audio since mark(); a write still running is not counted yet.
  bool written_since_mark() const { return this->written_.load() != this->marked_.load(); }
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
  // 32 bit: native atomics on every ESP32; a wrap needs 2^32 writes between the mark and the check
  std::atomic<uint32_t> written_{0};
  std::atomic<uint32_t> marked_{0};
  std::atomic<uint8_t> writers_{0};
  // A byte, not bool: GCC on Xtensa calls out for an atomic<bool> load
  std::atomic<uint8_t> open_{0};
};

}  // namespace esphome::i2s_audio
