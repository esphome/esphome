#include <gtest/gtest.h>

#include <cstdint>

#include "esphome/components/sensor/sensor.h"

namespace esphome::sensor::testing {

class LayoutSensor : public Sensor {
 public:
  uintptr_t small_members_size() const {
    return reinterpret_cast<uintptr_t>(&this->state) - reinterpret_cast<uintptr_t>(&this->flags_);
  }
};

// The flags of EntityBase and the small members of Sensor share one 32-bit word; one byte more costs 4 per entity
TEST(SensorLayout, SmallMembersFitInTheWordOfTheFlags) { EXPECT_EQ(LayoutSensor().small_members_size(), 4u); }

}  // namespace esphome::sensor::testing
