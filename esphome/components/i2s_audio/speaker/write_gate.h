#pragma once

#include <atomic>
#include <cstdint>

namespace esphome::i2s_audio {

/// @brief Lets the speaker task close or drop only when no play() write is running, so each write is either
/// kept or refused.
class WriteGate final {
 public:
  /// @brief Speaker task: accept writes, once its ring buffer exists.
  void open() { this->open_.store(1); }
  /// @brief Speaker task: refuse writes from now on.
  void close() { this->open_.store(0); }

  /// @brief stop(): refuse writes until the speaker task has dropped the audio held at this stop.
  void stop() { this->stops_.fetch_add(1); }
  /// @brief Speaker task, when it starts with an empty buffer: earlier stops have nothing left to drop.
  void forget_stops() { this->handled_.store(this->stops_.load()); }
  /// @brief Stops so far; a write that began before the latest one carries audio from before it.
  uint32_t stop_count() const { return this->stops_.load(); }
  /// @brief Whether a stop waits for its drop.
  bool stop_pending() const { return this->handled_.load() != this->stops_.load(); }
  /// @brief Speaker task: whether a stop waits and no write runs. If true, drop the buffer, then end_drop(stop).
  bool begin_drop(uint32_t &stop) const {
    stop = this->stops_.load();
    return stop != this->handled_.load() && this->writers_.load() == 0;
  }
  /// @brief Speaker task: the audio held at this stop is dropped.
  void end_drop(uint32_t stop) { this->handled_.store(stop); }

  /// @brief Writer: whether the write may go ahead. If true, call end_write() after it.
  bool begin_write() {
    this->writers_.fetch_add(1);
    // Counted as a writer first, so a drop that sees none also sees this refusal
    if (this->open_.load() != 0 && !this->stop_pending()) {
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

 private:
  // stop() counts up and each drop catches up, so no order of the two can leave writes let in
  std::atomic<uint32_t> stops_{0};
  std::atomic<uint32_t> handled_{0};
  // 32 bit: a byte wide atomic add is a masked retry loop on Xtensa and RISC-V
  std::atomic<uint32_t> writers_{0};
  // A byte, not bool: GCC on Xtensa calls out for an atomic<bool> load
  std::atomic<uint8_t> open_{0};
};

}  // namespace esphome::i2s_audio
