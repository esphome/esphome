#include <gtest/gtest.h>

#include <cstdint>

#include "esphome/components/sensor/sensor.h"

namespace esphome::sensor::testing {

class LayoutSensor : public Sensor {
 public:
  uintptr_t flags_address() const { return reinterpret_cast<uintptr_t>(&this->flags_); }
  uintptr_t last_small_member_address() const { return reinterpret_cast<uintptr_t>(&this->sensor_flags_); }
  uintptr_t next_member_address() const { return reinterpret_cast<uintptr_t>(&this->state); }
};

// One byte past the padding of EntityBase costs 4 bytes per entity
TEST(SensorLayout, SmallMembersFitInTheWordOfTheFlags) {
  LayoutSensor entity;
  EXPECT_EQ(entity.last_small_member_address() - entity.flags_address(), 3u);
  EXPECT_EQ(entity.next_member_address() - entity.flags_address(), 4u);
}

}  // namespace esphome::sensor::testing
