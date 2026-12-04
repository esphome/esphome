#include <gtest/gtest.h>

#include "esphome/core/entity_base.h"

namespace esphome::core::testing {

class DispatchFlagEntity : public EntityBase {
 public:
  void configure(uint32_t fields) { this->configure_entity_("entity", 0x1234, fields); }
  bool has_dispatch_calls() const { return this->has_dispatch_calls_(); }
  void set_dispatch_calls() { this->set_dispatch_calls_(); }
  static void set_dispatch_calls(EntityBase *const *entities, size_t count) { set_dispatch_calls_(entities, count); }
};

static constexpr uint32_t OTHER_FLAGS = (1U << ENTITY_FIELD_INTERNAL_SHIFT) |
                                        (1U << ENTITY_FIELD_DISABLED_BY_DEFAULT_SHIFT) |
                                        (ENTITY_CATEGORY_DIAGNOSTIC << ENTITY_FIELD_ENTITY_CATEGORY_SHIFT);

TEST(EntityDispatchFlag, OnlyTheSetterSetsIt) {
  DispatchFlagEntity entity;
  entity.configure(OTHER_FLAGS);
  EXPECT_FALSE(entity.has_dispatch_calls());
  entity.set_dispatch_calls();
  EXPECT_TRUE(entity.has_dispatch_calls());
  // The other flags are left alone
  EXPECT_TRUE(entity.is_internal());
  EXPECT_TRUE(entity.is_disabled_by_default());
  EXPECT_EQ(entity.get_entity_category(), ENTITY_CATEGORY_DIAGNOSTIC);
}

TEST(EntityDispatchFlag, TableSetsEachEntity) {
  DispatchFlagEntity a, b, c;
  EntityBase *const table[] = {&a, &b};
  DispatchFlagEntity::set_dispatch_calls(table, 2);
  EXPECT_TRUE(a.has_dispatch_calls());
  EXPECT_TRUE(b.has_dispatch_calls());
  EXPECT_FALSE(c.has_dispatch_calls());
}

}  // namespace esphome::core::testing
