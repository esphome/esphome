#include <gtest/gtest.h>

#include "esphome/core/application.h"

namespace esphome::testing {

class PlainComponent : public Component {};
class ViaPollingComponent : public PollingComponent {};
class LoopComponent : public Component {
 public:
  void loop() override {}
};
class VirtualComponent : public virtual Component {};  // NOLINT(fuchsia-virtual-inheritance)
class ViaVirtualComponent : public VirtualComponent {};
class ViaVirtualPollingComponent : public virtual PollingComponent {};  // NOLINT(fuchsia-virtual-inheritance)

// APP_COMPONENT_LIST converts each component's address to Component * at compile time,
// which only works without a virtual base on the way
static_assert(app_lists::HasNonVirtualComponentBase<PlainComponent>::value);
static_assert(app_lists::HasNonVirtualComponentBase<ViaPollingComponent>::value);
static_assert(!app_lists::HasNonVirtualComponentBase<VirtualComponent>::value);
static_assert(!app_lists::HasNonVirtualComponentBase<ViaVirtualComponent>::value);
static_assert(!app_lists::HasNonVirtualComponentBase<ViaVirtualPollingComponent>::value);

TEST(ComponentRegistration, SourceAndLoopFlag) {
  EXPECT_EQ(app_lists::component_registration<PlainComponent>(3), 3);
  EXPECT_EQ(app_lists::component_registration<LoopComponent>(5), 5 | (COMPONENT_HAS_LOOP << 8));
}

}  // namespace esphome::testing
