#include <gtest/gtest.h>

#include <cstdint>

#include "esphome/components/bluetooth_connection/rssi_read_queue.h"

namespace esphome::bluetooth_connection::testing {

static constexpr uint8_t NO_SLOT = RssiReadQueue::NO_SLOT;
static constexpr uint32_t TIMEOUT = RssiReadQueue::READ_TIMEOUT_MS;

TEST(RssiReadQueue, ReadsOneSlotAtATime) {
  RssiReadQueue queue;
  EXPECT_EQ(queue.start_next(0), NO_SLOT);
  for (uint8_t slot = 0; slot < 3; slot++)
    queue.request(slot);
  for (uint8_t slot = 0; slot < 3; slot++) {
    EXPECT_EQ(queue.start_next(0), slot);
    EXPECT_EQ(queue.start_next(0), NO_SLOT);  // still in progress
    EXPECT_TRUE(queue.finish(slot));
  }
  EXPECT_EQ(queue.start_next(0), NO_SLOT);
}

TEST(RssiReadQueue, LastSlotFits) {
  RssiReadQueue queue;
  queue.request(RssiReadQueue::MAX_SLOTS - 1);
  EXPECT_EQ(queue.start_next(0), RssiReadQueue::MAX_SLOTS - 1);
}

TEST(RssiReadQueue, LostReplyTimesOutAcrossTheClockWrap) {
  RssiReadQueue queue;
  const uint32_t start = UINT32_MAX - 100;
  EXPECT_EQ(queue.timed_out(start), NO_SLOT);
  queue.request(0);
  queue.request(1);
  queue.start_next(start);
  EXPECT_EQ(queue.timed_out(start + TIMEOUT - 1), NO_SLOT);
  EXPECT_EQ(queue.timed_out(start + TIMEOUT), 0);
  EXPECT_TRUE(queue.finish(0));
  EXPECT_EQ(queue.start_next(start + TIMEOUT), 1);
}

TEST(RssiReadQueue, LateReplyDoesNotAnswerANewerRequest) {
  RssiReadQueue queue;
  queue.request(0);
  queue.request(1);
  queue.start_next(0);
  queue.finish(0);  // timed out
  EXPECT_EQ(queue.start_next(0), 1);
  queue.request(0);
  EXPECT_FALSE(queue.finish(0));
  EXPECT_TRUE(queue.finish(1));
  EXPECT_EQ(queue.start_next(0), 0);
}

TEST(RssiReadQueue, ReusedSlotGetsItsOwnRead) {
  RssiReadQueue queue;
  queue.request(0);
  queue.start_next(0);
  queue.drop(0);  // disconnected
  queue.request(0);
  EXPECT_EQ(queue.start_next(0), NO_SLOT);
  EXPECT_FALSE(queue.finish(0));
  EXPECT_EQ(queue.start_next(0), 0);
  EXPECT_TRUE(queue.finish(0));
}

TEST(RssiReadQueue, RequestDuringTheReadSharesTheReply) {
  RssiReadQueue queue;
  queue.request(0);
  queue.start_next(0);
  queue.request(0);
  EXPECT_TRUE(queue.finish(0));
  EXPECT_EQ(queue.start_next(0), NO_SLOT);
}

TEST(RssiReadQueue, DropAllForgetsEveryRequest) {
  RssiReadQueue queue;
  queue.request(0);
  queue.request(1);
  queue.start_next(0);
  queue.drop_all();
  EXPECT_FALSE(queue.finish(0));
  EXPECT_EQ(queue.start_next(0), NO_SLOT);
}

}  // namespace esphome::bluetooth_connection::testing
