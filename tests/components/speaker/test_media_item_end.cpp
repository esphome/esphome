#include <gtest/gtest.h>

#include "esphome/components/speaker/media_item_end.h"

namespace esphome::speaker::testing {

TEST(MediaItemEndLatch, EndIsKeptUntilTaken) {
  MediaItemEndLatch end;
  end.finished();  // the media item ends while an announcement holds the playlist back
  EXPECT_EQ(end.take(), MediaItemEnd::MEDIA_ITEM_END_FINISHED);
  EXPECT_EQ(end.take(), MediaItemEnd::MEDIA_ITEM_END_NONE);
}

TEST(MediaItemEndLatch, FailureWinsOverTheStop) {
  MediaItemEndLatch end;
  end.failed();
  end.finished();
  EXPECT_EQ(end.take(), MediaItemEnd::MEDIA_ITEM_END_FAILED);
}

TEST(MediaItemEndLatch, ClearForgetsAnEnd) {
  MediaItemEndLatch end;
  end.finished();
  end.clear();
  EXPECT_EQ(end.take(), MediaItemEnd::MEDIA_ITEM_END_NONE);
}

}  // namespace esphome::speaker::testing
