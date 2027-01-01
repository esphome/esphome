#include <gtest/gtest.h>

#include "esphome/components/speaker/playlist_item_end.h"

namespace esphome::speaker::testing {

TEST(PlaylistItemEnd, EndDuringAnnouncementIsKeptUntilTheAnnouncementEnds) {
  PlaylistItemEnd end;
  end.observe(true, false);  // media playing, announcement starts
  end.observe(true, true);   // media ends while the announcement holds the playlist back
  end.observe(false, true);  // still announcing
  end.observe(false, true);  // announcement over, the playlist is handled now
  EXPECT_TRUE(end.take());
  EXPECT_FALSE(end.take());
}

TEST(PlaylistItemEnd, StopWithoutPlayingIsNotAnEnd) {
  PlaylistItemEnd end;
  end.observe(false, true);
  EXPECT_FALSE(end.take());
}

TEST(PlaylistItemEnd, ClearForgetsAnEnd) {
  PlaylistItemEnd end;
  end.observe(true, true);
  end.clear();
  EXPECT_FALSE(end.take());
}

}  // namespace esphome::speaker::testing
