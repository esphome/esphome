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

// The flags of EntityBase and the small members of Sensor share one 32-bit word; one byte more costs 4 per entity
TEST(SensorLayout, SmallMembersFitInTheWordOfTheFlags) {
  LayoutSensor entity;
  EXPECT_EQ(entity.last_small_member_address() - entity.flags_address(), 3u);
  EXPECT_EQ(entity.next_member_address() - entity.flags_address(), 4u);
}

}  // namespace esphome::sensor::testing
