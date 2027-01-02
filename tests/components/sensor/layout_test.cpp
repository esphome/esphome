#include <gtest/gtest.h>

#include "esphome/components/sensor/sensor.h"

namespace esphome::sensor::testing {

class LayoutSensor : public Sensor {
 public:
  ptrdiff_t small_members_size() const {
    return reinterpret_cast<const uint8_t *>(&this->state) - reinterpret_cast<const uint8_t *>(&this->info_ + 1);
  }
};

// The flags of EntityBase and the small members of Sensor share one 32-bit word; one byte more costs 4 per sensor
TEST(SensorLayout, SmallMembersFitInTheWordOfTheFlags) { EXPECT_EQ(LayoutSensor().small_members_size(), 4); }

}  // namespace esphome::sensor::testing
