#include <gtest/gtest.h>

#include "esphome/core/entity_base.h"

namespace esphome::core::testing {

class DispatchFlagEntity : public EntityBase {
 public:
  void configure(uint32_t fields) { this->configure_entity_("entity", 0x1234, fields); }
  bool has_dispatch_calls() const { return this->has_dispatch_calls_(); }
};

static constexpr uint32_t DISPATCH = 1U << ENTITY_FIELD_DISPATCH_SHIFT;
static constexpr uint32_t OTHER_FLAGS = (1U << ENTITY_FIELD_INTERNAL_SHIFT) |
                                        (1U << ENTITY_FIELD_DISABLED_BY_DEFAULT_SHIFT) |
                                        (ENTITY_CATEGORY_DIAGNOSTIC << ENTITY_FIELD_ENTITY_CATEGORY_SHIFT);

TEST(EntityDispatchFlag, FollowsBit28Only) {
  DispatchFlagEntity entity;
  entity.configure(0);
  EXPECT_FALSE(entity.has_dispatch_calls());
  entity.configure(DISPATCH);
  EXPECT_TRUE(entity.has_dispatch_calls());
  // The other flags do not set it
  entity.configure(OTHER_FLAGS);
  EXPECT_FALSE(entity.has_dispatch_calls());
}

TEST(EntityDispatchFlag, LeavesTheOtherFlagsAlone) {
  DispatchFlagEntity entity;
  entity.configure(OTHER_FLAGS | DISPATCH);
  EXPECT_TRUE(entity.has_dispatch_calls());
  EXPECT_TRUE(entity.is_internal());
  EXPECT_TRUE(entity.is_disabled_by_default());
  EXPECT_EQ(entity.get_entity_category(), ENTITY_CATEGORY_DIAGNOSTIC);
  entity.configure(DISPATCH);
  EXPECT_FALSE(entity.is_internal());
  EXPECT_FALSE(entity.is_disabled_by_default());
  EXPECT_EQ(entity.get_entity_category(), ENTITY_CATEGORY_NONE);
}

}  // namespace esphome::core::testing
