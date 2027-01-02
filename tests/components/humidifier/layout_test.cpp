#include <gtest/gtest.h>

#include <cstdint>

#include "esphome/components/humidifier/humidifier.h"

namespace esphome::humidifier::testing {

class LayoutHumidifier : public Humidifier {
 public:
  uintptr_t small_member_offset() const {
    return reinterpret_cast<uintptr_t>(&this->mode_) - reinterpret_cast<uintptr_t>(&this->flags_);
  }

 protected:
  void control(const HumidifierCall &call) override {}
};

// One byte past the padding of EntityBase costs 4 bytes per entity
TEST(HumidifierLayout, SmallMembersFollowTheFlags) { EXPECT_EQ(LayoutHumidifier().small_member_offset(), 1u); }

}  // namespace esphome::humidifier::testing
