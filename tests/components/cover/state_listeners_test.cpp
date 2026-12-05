#include <gtest/gtest.h>

#include <string>

#include "esphome/components/cover/cover.h"
#include "../listener_block_testing.h"

namespace esphome::cover::testing {

using esphome::listener_testing::install_listener_block;
using esphome::listener_testing::listener_block;

static std::string seen;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

static void first() { seen.push_back('1'); }
static void second() { seen.push_back('2'); }

using Block = ConstantCallbackBlock<void(), 2>;

class ListenerCover final : public Cover {
 public:
  CoverTraits get_traits() override { return {}; }
  // As generated setup() does: point the state callbacks at a constant block
  void install_listeners(Block &block) { install_listener_block(this->state_callback_, block); }

 protected:
  void control(const CoverCall & /*call*/) override {}
};

// Declared before the cover so it outlives it, as a block in flash does
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
static Block block = listener_block(&first, &second);

// The flash listeners run in order on each publish, before callbacks added at run time
TEST(CoverStateListeners, FlashBlockThenRuntimeCallbacks) {
  ListenerCover cover;
  cover.install_listeners(block);
  cover.add_on_state_callback([]() { seen.push_back('3'); });
  seen.clear();

  cover.publish_state(false);
  cover.position = COVER_CLOSED;
  cover.publish_state(false);
  EXPECT_EQ(seen, "123123");
}

}  // namespace esphome::cover::testing
