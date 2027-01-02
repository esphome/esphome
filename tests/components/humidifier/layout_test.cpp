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

// The small members of Humidifier are in the padding after the flags of EntityBase; anywhere else they cost 4 bytes
TEST(HumidifierLayout, SmallMembersFollowTheFlags) { EXPECT_EQ(LayoutHumidifier().small_member_offset(), 1u); }

}  // namespace esphome::humidifier::testing
