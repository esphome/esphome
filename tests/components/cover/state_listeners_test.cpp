#include <gtest/gtest.h>

#include <string>

#include "esphome/components/cover/cover.h"
#include "esphome/core/helpers.h"

namespace esphome::cover::testing {

static std::string seen;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

static void first() { seen.push_back('1'); }
static void second() { seen.push_back('2'); }

using Block = ConstantCallbackBlock<void(), 2>;

class ListenerCover final : public Cover {
 public:
  CoverTraits get_traits() override { return {}; }
  // As generated setup() does: point the state callbacks at a constant block
  void install_listeners(Block &record) {
    record.manager = &this->state_callback_;
    callback_blocks_install(&record, 1);
  }

 protected:
  void control(const CoverCall & /*call*/) override {}
};

// Declared before the cover so it outlives it, as a block in flash does
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
static Block block{nullptr,
                   {CallbackBlockHeader::FLASH | 2u},
                   {{&callback_function_thunk<>, reinterpret_cast<void *>(&first)},
                    {&callback_function_thunk<>, reinterpret_cast<void *>(&second)}}};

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
