#pragma once

#include <cstdint>

namespace esphome::speaker {

enum class MediaItemEnd : uint8_t {
  MEDIA_ITEM_END_NONE,
  MEDIA_ITEM_END_FINISHED,
  MEDIA_ITEM_END_FAILED,
};

/// How the current media item ended, kept until the playlist moves on; an announcement can hold that back.
/// A failure wins over the stop that follows it.
class MediaItemEndLatch final {
 public:
  void finished() {
    if (this->end_ == MediaItemEnd::MEDIA_ITEM_END_NONE)
      this->end_ = MediaItemEnd::MEDIA_ITEM_END_FINISHED;
  }
  void failed() { this->end_ = MediaItemEnd::MEDIA_ITEM_END_FAILED; }
  void clear() { this->end_ = MediaItemEnd::MEDIA_ITEM_END_NONE; }
  /// Returns how the item ended, and forgets it.
  MediaItemEnd take() {
    const MediaItemEnd end = this->end_;
    this->clear();
    return end;
  }

 private:
  MediaItemEnd end_{MediaItemEnd::MEDIA_ITEM_END_NONE};
};

}  // namespace esphome::speaker
