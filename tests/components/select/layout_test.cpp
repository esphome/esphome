#include <gtest/gtest.h>

#include <cstdint>

#include "esphome/components/select/select.h"

namespace esphome::select::testing {

class LayoutSelect : public Select {
 public:
  uintptr_t small_member_offset() const {
    return reinterpret_cast<uintptr_t>(&this->active_index_) - reinterpret_cast<uintptr_t>(&this->flags_);
  }

 protected:
  void control(size_t index) override {}
};

// One byte past the padding of EntityBase costs 4 bytes per entity
TEST(SelectLayout, SmallMembersFollowTheFlags) { EXPECT_EQ(LayoutSelect().small_member_offset(), 2u); }

}  // namespace esphome::select::testing
