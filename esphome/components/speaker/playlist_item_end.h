#pragma once

namespace esphome::speaker {

/// Remembers that the current playlist item played to its end until the playlist moves on. The pipeline can stop
/// while an announcement holds the media playlist back, so the stop must not be judged on the pass that handles it.
class PlaylistItemEnd {
 public:
  /// Called on every loop pass with the pipeline state of the previous pass and of this one.
  void observe(bool was_playing, bool stopped) {
    if (was_playing && stopped)
      this->finished_ = true;
  }
  /// Returns whether the item finished, and forgets it.
  bool take() {
    const bool finished = this->finished_;
    this->finished_ = false;
    return finished;
  }
  void clear() { this->finished_ = false; }

 protected:
  bool finished_{false};
};

}  // namespace esphome::speaker
