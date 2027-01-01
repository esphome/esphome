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
  /// @brief Speaker task: refuse writes from now on.
  void close() { this->open_.store(0); }

  /// @brief Writer: whether the write may go ahead. If true, call end_write() after it.
  bool begin_write() {
    this->writers_.fetch_add(1);
    if (this->open_.load() != 0) {
      this->accepted_.fetch_add(1);
      return true;
    }
    this->writers_.fetch_sub(1);
    return false;
  }
  void end_write() { this->writers_.fetch_sub(1); }

  /// @brief Speaker task: closes unless a write is running or has_data() is true.
  /// @return Whether the gate closed
  /// @brief Stopper: remember how many writes were let through, for close_if_no_write_since_mark().
  void mark() { this->marked_.store(this->accepted_.load()); }
  /// @brief Speaker task: closes unless a write is running or was let through since mark(), so the audio buffered
  /// at the mark may be dropped but a later write is kept.
  bool close_if_no_write_since_mark() {
    return this->close_if_drained([this]() { return this->accepted_.load() != this->marked_.load(); });
  }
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
  std::atomic<uint32_t> accepted_{0};
  std::atomic<uint32_t> marked_{0};
  std::atomic<uint8_t> writers_{0};
  // A byte, not bool: GCC on Xtensa calls out for an atomic<bool> load
  std::atomic<uint8_t> open_{0};
};

}  // namespace esphome::i2s_audio
