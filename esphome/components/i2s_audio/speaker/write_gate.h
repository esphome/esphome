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

  /// @brief stop(): refuse writes until the speaker task has dropped the audio held at this stop.
  void stop() { this->stops_.fetch_add(1); }
  /// @brief Speaker task, when it starts with an empty buffer: earlier stops have nothing left to drop.
  void forget_stops() { this->handled_.store(this->stops_.load()); }
  /// @brief Whether a stop waits for its drop.
  bool stop_pending() const { return this->handled_.load() != this->stops_.load(); }
  /// @brief Speaker task: whether a stop waits and no write runs, so everything buffered is from before it. If
  /// true, drop that audio, then call end_drop() with the same stop; a later stop keeps writes refused.
  bool begin_drop(uint32_t &stop) const {
    stop = this->stops_.load();
    return stop != this->handled_.load() && this->writers_.load() == 0;
  }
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
  // stop() counts up, the task catches up after each drop; one value, so no order of the two can leave it open
  std::atomic<uint32_t> stops_{0};
  std::atomic<uint32_t> handled_{0};
  std::atomic<uint8_t> writers_{0};
  // A byte, not bool: GCC on Xtensa calls out for an atomic<bool> load
  std::atomic<uint8_t> open_{0};
};

}  // namespace esphome::i2s_audio
