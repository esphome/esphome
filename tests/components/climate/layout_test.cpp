#include <gtest/gtest.h>

#include <cstdint>

#include "esphome/components/climate/climate.h"

namespace esphome::climate::testing {

class LayoutClimate : public Climate {
 public:
  ClimateTraits traits() override { return {}; }
  uintptr_t flags_address() const { return reinterpret_cast<uintptr_t>(&this->flags_); }
  uintptr_t last_small_member_address() const { return reinterpret_cast<uintptr_t>(&this->swing_mode); }
  uintptr_t next_member_address() const { return reinterpret_cast<uintptr_t>(&this->current_temperature); }

 protected:
  void control(const ClimateCall &call) override {}
};

// The flags of EntityBase and the small members of Climate share one 32-bit word; one byte more costs 4 per entity
TEST(ClimateLayout, SmallMembersFitInTheWordOfTheFlags) {
  LayoutClimate entity;
  EXPECT_EQ(entity.last_small_member_address() - entity.flags_address(), 3u);
  EXPECT_EQ(entity.next_member_address() - entity.flags_address(), 4u);
}

}  // namespace esphome::climate::testing
