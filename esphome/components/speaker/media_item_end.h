#pragma once

#include <cstdint>

namespace esphome::speaker {

enum class MediaItemEnd : uint8_t {
  MEDIA_ITEM_END_NONE,
  MEDIA_ITEM_END_FINISHED,
  MEDIA_ITEM_END_FAILED,
  // A stop was asked for; the pipeline stopping next is not the end of an item
  MEDIA_ITEM_END_STOPPING,
};

/// How the current media item ended, kept until the playlist moves on; an announcement can hold that back.
/// A failure wins over the stop that follows it.
class MediaItemEndLatch final {
 public:
  /// The pipeline reached STOPPED; was_playing tells whether it was playing on the pass before.
  void pipeline_stopped(bool was_playing) {
    if (this->end_ == MediaItemEnd::MEDIA_ITEM_END_STOPPING) {
      this->clear();
    } else if (was_playing && this->end_ == MediaItemEnd::MEDIA_ITEM_END_NONE) {
      this->end_ = MediaItemEnd::MEDIA_ITEM_END_FINISHED;
    }
  }
  void failed() {
    if (this->end_ != MediaItemEnd::MEDIA_ITEM_END_STOPPING)
      this->end_ = MediaItemEnd::MEDIA_ITEM_END_FAILED;
  }
  /// A stop of a pipeline that has not stopped yet was asked for.
  void stopping() { this->end_ = MediaItemEnd::MEDIA_ITEM_END_STOPPING; }
  void clear() { this->end_ = MediaItemEnd::MEDIA_ITEM_END_NONE; }
  /// Returns how the item ended, and forgets it.
  MediaItemEnd take() {
    if (this->end_ == MediaItemEnd::MEDIA_ITEM_END_STOPPING)
      return MediaItemEnd::MEDIA_ITEM_END_NONE;
    const MediaItemEnd end = this->end_;
    this->clear();
    return end;
  }

 private:
  MediaItemEnd end_{MediaItemEnd::MEDIA_ITEM_END_NONE};
};

}  // namespace esphome::speaker
