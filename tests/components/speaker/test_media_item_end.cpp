#include <gtest/gtest.h>

#include "esphome/components/speaker/media_item_end.h"

namespace esphome::speaker::testing {

TEST(MediaItemEndLatch, EndIsKeptUntilTaken) {
  MediaItemEndLatch end;
  end.pipeline_stopped(true);  // the media item ends while an announcement holds the playlist back
  EXPECT_EQ(end.take(), MediaItemEnd::MEDIA_ITEM_END_FINISHED);
  EXPECT_EQ(end.take(), MediaItemEnd::MEDIA_ITEM_END_NONE);
}

TEST(MediaItemEndLatch, StopWithoutPlayingIsNotAnEnd) {
  MediaItemEndLatch end;
  end.pipeline_stopped(false);
  EXPECT_EQ(end.take(), MediaItemEnd::MEDIA_ITEM_END_NONE);
}

TEST(MediaItemEndLatch, FailureWinsOverTheStop) {
  MediaItemEndLatch end;
  end.failed();
  end.pipeline_stopped(true);
  EXPECT_EQ(end.take(), MediaItemEnd::MEDIA_ITEM_END_FAILED);
}

TEST(MediaItemEndLatch, AskedStopIsNotAnEnd) {
  MediaItemEndLatch end;
  end.stopping();
  EXPECT_EQ(end.take(), MediaItemEnd::MEDIA_ITEM_END_NONE);  // an item enqueued before the stop completes
  end.pipeline_stopped(true);
  EXPECT_EQ(end.take(), MediaItemEnd::MEDIA_ITEM_END_NONE);
  end.pipeline_stopped(true);  // the enqueued item then plays to its end
  EXPECT_EQ(end.take(), MediaItemEnd::MEDIA_ITEM_END_FINISHED);
}

TEST(MediaItemEndLatch, ErrorAfterAnAskedStopIsNotAnEnd) {
  MediaItemEndLatch end;
  end.stopping();
  end.failed();
  end.pipeline_stopped(false);
  EXPECT_EQ(end.take(), MediaItemEnd::MEDIA_ITEM_END_NONE);
}

// A stop asked for after the item ended or failed discards that end, so the next item is not dropped
TEST(MediaItemEndLatch, AskedStopDiscardsALatchedEnd) {
  for (const bool failed : {false, true}) {
    MediaItemEndLatch end;
    if (failed) {
      end.failed();
    } else {
      end.pipeline_stopped(true);
    }
    end.stopping();
    EXPECT_EQ(end.take(), MediaItemEnd::MEDIA_ITEM_END_NONE);
    end.pipeline_stopped(true);
    EXPECT_EQ(end.take(), MediaItemEnd::MEDIA_ITEM_END_NONE);
  }
}

TEST(MediaItemEndLatch, ClearForgetsAnEnd) {
  MediaItemEndLatch end;
  end.pipeline_stopped(true);
  end.clear();
  EXPECT_EQ(end.take(), MediaItemEnd::MEDIA_ITEM_END_NONE);
}

}  // namespace esphome::speaker::testing
