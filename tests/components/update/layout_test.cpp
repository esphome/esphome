#include <gtest/gtest.h>

#include <cstdint>

#include "esphome/components/update/update_entity.h"

namespace esphome::update::testing {

class LayoutUpdateEntity : public UpdateEntity {
 public:
  void perform(bool force) override {}
  void check() override {}
  uintptr_t small_member_offset() const {
    return reinterpret_cast<uintptr_t>(&this->state_) - reinterpret_cast<uintptr_t>(&this->flags_);
  }
};

// The small members of UpdateEntity are in the padding after the flags of EntityBase; anywhere else they cost 4 bytes
TEST(UpdateEntityLayout, SmallMembersFollowTheFlags) { EXPECT_EQ(LayoutUpdateEntity().small_member_offset(), 1u); }

}  // namespace esphome::update::testing
