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

// One byte past the padding of EntityBase costs 4 bytes per entity
TEST(UpdateEntityLayout, SmallMembersFollowTheFlags) { EXPECT_EQ(LayoutUpdateEntity().small_member_offset(), 1u); }

}  // namespace esphome::update::testing
