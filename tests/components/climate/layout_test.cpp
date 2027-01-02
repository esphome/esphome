#include <gtest/gtest.h>

#include <cstdint>

#include "esphome/components/climate/climate.h"

namespace esphome::climate::testing {

class LayoutClimate : public Climate {
 public:
  ClimateTraits traits() override { return {}; }
  uintptr_t small_members_size() const {
    return reinterpret_cast<uintptr_t>(&this->current_temperature) - reinterpret_cast<uintptr_t>(&this->flags_);
  }

 protected:
  void control(const ClimateCall &call) override {}
};

// The flags of EntityBase and the small members of Climate share one 32-bit word; one byte more costs 4 per entity
TEST(ClimateLayout, SmallMembersFitInTheWordOfTheFlags) { EXPECT_EQ(LayoutClimate().small_members_size(), 4u); }

}  // namespace esphome::climate::testing
