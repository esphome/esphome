#include <gtest/gtest.h>

#include "esphome/components/copy/cover/copy_cover.h"

namespace esphome::copy::testing {

class SourceCover final : public cover::Cover {
 public:
  cover::CoverTraits get_traits() override { return {}; }

 protected:
  void control(const cover::CoverCall & /*call*/) override {}
};

TEST(CopyCover, FollowsTheSourceOnlyOnceSetUp) {
  SourceCover source;
  CopyCover copy;
  copy.set_source(&source);
  copy.position = cover::COVER_OPEN;

  // The source's boot restore runs before the copy's setup and must not reach it
  source.position = cover::COVER_CLOSED;
  source.publish_state(false);
  copy.on_source_state();
  EXPECT_EQ(copy.position, cover::COVER_OPEN);

  // setup() copies the source's state, later changes follow it
  copy.call();
  EXPECT_EQ(copy.position, cover::COVER_CLOSED);
  source.position = 0.25f;
  source.current_operation = cover::COVER_OPERATION_OPENING;
  copy.on_source_state();
  EXPECT_EQ(copy.position, 0.25f);
  EXPECT_EQ(copy.current_operation, cover::COVER_OPERATION_OPENING);
}

}  // namespace esphome::copy::testing
