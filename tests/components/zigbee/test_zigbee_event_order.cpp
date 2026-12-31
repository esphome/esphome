#include <gtest/gtest.h>

#include <cstdint>

#include "esphome/components/zigbee/zigbee_event_order.h"

namespace esphome::zigbee::testing {

// The order seen on a board: the hub's value is queued, a local change writes the attributes, and the queue
// delivers the value one loop pass later. The value is older than the write and must not reach the light.
TEST(ZigbeeEventOrder, ValueQueuedBeforeTheWriteIsDroppedWhenDeliveredLater) {
  ZigbeeEventOrder order;
  order.queued();                               // value 90 queued by the Zigbee task
  const uint32_t write = order.queued_count();  // local change writes level 153
  // more loop passes go by before the queue delivers the value
  EXPECT_TRUE(queued_before_write(order.handled(), write));
}

TEST(ZigbeeEventOrder, ValueQueuedAfterTheWriteIsApplied) {
  ZigbeeEventOrder order;
  order.queued();
  EXPECT_FALSE(queued_before_write(order.handled(), 0));
  const uint32_t write = order.queued_count();
  order.queued();
  EXPECT_FALSE(queued_before_write(order.handled(), write));
}

TEST(ZigbeeEventOrder, OnlyTheValuesBeforeTheWriteAreDropped) {
  ZigbeeEventOrder order;
  order.queued();
  order.queued();
  const uint32_t write = order.queued_count();
  order.queued();
  EXPECT_TRUE(queued_before_write(order.handled(), write));
  EXPECT_TRUE(queued_before_write(order.handled(), write));
  EXPECT_FALSE(queued_before_write(order.handled(), write));
}

TEST(ZigbeeEventOrder, NoWriteYetAppliesEveryValue) {
  ZigbeeEventOrder order;
  order.queued();
  EXPECT_FALSE(queued_before_write(order.handled(), 0));
}

TEST(ZigbeeEventOrder, CountersWrap) {
  EXPECT_FALSE(queued_before_write(0, UINT32_MAX));
  EXPECT_TRUE(queued_before_write(UINT32_MAX, 0));
  EXPECT_TRUE(queued_before_write(UINT32_MAX, UINT32_MAX));
}

}  // namespace esphome::zigbee::testing
