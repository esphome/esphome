#include <gtest/gtest.h>

#include <vector>

#include "esphome/components/media_player/media_player.h"

namespace esphome::media_player::testing {

class PlainMediaPlayer : public MediaPlayer {
 public:
  MediaPlayerTraits get_traits() override { return {}; }

 protected:
  void control(const MediaPlayerCall & /*call*/) override {}
};

// A listener that publishes a new state from inside the dispatch: later listeners get the nested state,
// then the state the outer publish started with.
TEST(MediaPlayerRepublish, LaterListenerSeesEachPublishedState) {
  PlainMediaPlayer player;
  std::vector<MediaPlayerState> seen;
  player.add_on_state_callback([&player](MediaPlayerState state) {
    if (state == MEDIA_PLAYER_STATE_PLAYING) {
      player.state = MEDIA_PLAYER_STATE_PAUSED;
      player.publish_state();
    }
  });
  player.add_on_state_callback([&seen](MediaPlayerState state) { seen.push_back(state); });
  player.state = MEDIA_PLAYER_STATE_PLAYING;
  player.publish_state();
  EXPECT_EQ(seen, (std::vector<MediaPlayerState>{MEDIA_PLAYER_STATE_PAUSED, MEDIA_PLAYER_STATE_PLAYING}));
}

}  // namespace esphome::media_player::testing
