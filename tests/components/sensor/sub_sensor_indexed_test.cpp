#include <gtest/gtest.h>

#include "esphome/components/sensor/sensor_with_dedup.h"

namespace esphome::sensor::testing {

class IndexedHub {
  struct Slot {
    Sensor *plain{nullptr};
    SensorWithDedup<uint8_t> dedup{};
  };

  SUB_SENSOR_INDEXED(plain, slots_, plain)
  SUB_SENSOR_INDEXED_WITH_DEDUP(dedup, slots_, dedup)

  Sensor *plain(uint8_t idx) const { return this->slots_[idx].plain; }
  Sensor *dedup(uint8_t idx) const { return this->slots_[idx].dedup.get_sensor(); }

 protected:
  Slot slots_[2];
};

TEST(SubSensorIndexedTest, SettersStoreIntoTheIndexedField) {
  IndexedHub hub;
  Sensor a, b;
  hub.set_plain_sensor(1, &a);
  hub.set_dedup_sensor(0, &b);
  EXPECT_EQ(hub.plain(0), nullptr);
  EXPECT_EQ(hub.plain(1), &a);
  EXPECT_EQ(hub.dedup(0), &b);
  EXPECT_EQ(hub.dedup(1), nullptr);
}

}  // namespace esphome::sensor::testing
