#include <gtest/gtest.h>

#include <cstdint>

#include "esphome/components/fan/fan.h"

namespace esphome::fan::testing {

class LayoutFan : public Fan {
 public:
  FanTraits get_traits() override { return {}; }
  uintptr_t small_members_size() const {
    return reinterpret_cast<uintptr_t>(&this->speed) - reinterpret_cast<uintptr_t>(&this->flags_);
  }

 protected:
  void control(const FanCall &call) override {}
};

// The flags of EntityBase and the small members of Fan share one 32-bit word; one byte more costs 4 per entity
TEST(FanLayout, SmallMembersFitInTheWordOfTheFlags) { EXPECT_EQ(LayoutFan().small_members_size(), 4u); }

}  // namespace esphome::fan::testing
