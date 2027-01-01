#pragma once

#include <atomic>
#include <cstdint>

namespace esphome::i2s_audio {

/// @brief Lets the speaker task stop on its idle timeout without dropping audio that play() is adding.
/// Every write runs between begin_write() and end_write(); the task closes only when no write is running and
/// nothing is buffered, so a write either lands before the close and keeps the task running, or is refused.
class WriteGate final {
 public:
  /// @brief Speaker task: accept writes, once its ring buffer exists.
  void open() { this->open_.store(1); }
  /// @brief Refuse writes from now on; stop() closes it so nothing lands between a stop and its drop.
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
  /// @brief Writer: the write is over.
  void end_write() { this->writers_.fetch_sub(1); }

  /// @brief Speaker task: closes, and reports whether no write is running, so the buffer no longer changes.
  bool close_when_no_writer() {
    this->close();
    return this->writers_.load() == 0;
  }
  /// @brief Speaker task: closes unless a write is running or has_data() is true.
  /// @return Whether the gate closed
  template<typename F> bool close_if_drained(F &&has_data) {
    // Checked after the close: a write that started before it is counted, one that ended left its data behind
    if (this->close_when_no_writer() && !has_data()) {
      return true;
    }
    this->open();
    return false;
  }

 private:
  std::atomic<uint8_t> writers_{0};
  // A byte, not bool: GCC on Xtensa calls out for an atomic<bool> load
  std::atomic<uint8_t> open_{0};
};

}  // namespace esphome::i2s_audio
