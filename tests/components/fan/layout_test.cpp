#include <gtest/gtest.h>

#include <cstdint>

#include "esphome/components/fan/fan.h"

namespace esphome::fan::testing {

class LayoutFan : public Fan {
 public:
  FanTraits get_traits() override { return {}; }
  uintptr_t flags_address() const { return reinterpret_cast<uintptr_t>(&this->flags_); }
  uintptr_t last_small_member_address() const { return reinterpret_cast<uintptr_t>(&this->oscillating); }
  uintptr_t next_member_address() const { return reinterpret_cast<uintptr_t>(&this->speed); }

 protected:
  void control(const FanCall &call) override {}
};

// One byte past the padding of EntityBase costs 4 bytes per entity
TEST(FanLayout, SmallMembersFitInTheWordOfTheFlags) {
  LayoutFan entity;
  EXPECT_EQ(entity.last_small_member_address() - entity.flags_address(), 3u);
  EXPECT_EQ(entity.next_member_address() - entity.flags_address(), 4u);
}

}  // namespace esphome::fan::testing
