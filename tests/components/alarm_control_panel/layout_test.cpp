#include <gtest/gtest.h>

#include <cstdint>

#include "esphome/components/alarm_control_panel/alarm_control_panel.h"

namespace esphome::alarm_control_panel::testing {

class LayoutAlarmControlPanel : public AlarmControlPanel {
 public:
  uint32_t get_supported_features() const override { return 0; }
  bool get_requires_code() const override { return false; }
  bool get_requires_code_to_arm() const override { return false; }
  uintptr_t small_member_offset() const {
    return reinterpret_cast<uintptr_t>(&this->desired_state_) - reinterpret_cast<uintptr_t>(&this->flags_);
  }

 protected:
  void control(const AlarmControlPanelCall &call) override {}
};

// The small members of AlarmControlPanel are in the padding after the flags of EntityBase; anywhere else they cost 4
// bytes
TEST(AlarmControlPanelLayout, SmallMembersFollowTheFlags) {
  EXPECT_EQ(LayoutAlarmControlPanel().small_member_offset(), 2u);
}

}  // namespace esphome::alarm_control_panel::testing
