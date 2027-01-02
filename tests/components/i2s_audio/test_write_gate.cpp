#include <gtest/gtest.h>

#include "esphome/components/i2s_audio/speaker/write_gate.h"

namespace esphome::i2s_audio::testing {

TEST(I2SWriteGate, RefusesWritesUntilOpened) {
  WriteGate gate;
  EXPECT_FALSE(gate.begin_write());
  gate.open();
  EXPECT_TRUE(gate.begin_write());
  gate.end_write();
}

// A write that started before the close keeps the task running
TEST(I2SWriteGate, ReportsARunningWrite) {
  WriteGate gate;
  gate.open();
  ASSERT_TRUE(gate.begin_write());
  EXPECT_FALSE(gate.close_when_no_writer());
  gate.end_write();
  EXPECT_TRUE(gate.close_when_no_writer());
  EXPECT_FALSE(gate.begin_write());
}

// A write arriving after the close is refused, not lost, and releases its count
TEST(I2SWriteGate, RefusesAWriteAfterTheClose) {
  WriteGate gate;
  gate.open();
  EXPECT_TRUE(gate.close_when_no_writer());
  EXPECT_FALSE(gate.begin_write());
  EXPECT_TRUE(gate.close_when_no_writer());
  gate.open();
  EXPECT_TRUE(gate.begin_write());
  gate.end_write();
}

// A stop refuses writes until the task has dropped the audio held at it
TEST(I2SWriteGate, RefusesWritesFromAStopUntilItsDrop) {
  WriteGate gate;
  uint32_t stop;
  EXPECT_FALSE(gate.begin_drop(stop));
  gate.open();
  gate.stop();
  EXPECT_TRUE(gate.stop_pending());
  EXPECT_FALSE(gate.begin_write());
  ASSERT_TRUE(gate.begin_drop(stop));
  gate.end_drop(stop);
  EXPECT_FALSE(gate.stop_pending());
  EXPECT_FALSE(gate.begin_drop(stop));
  EXPECT_TRUE(gate.begin_write());
  gate.end_write();
}

// The drop waits for a write that was running at the stop
TEST(I2SWriteGate, WaitsForARunningWriteBeforeTheDrop) {
  WriteGate gate;
  uint32_t stop;
  gate.open();
  ASSERT_TRUE(gate.begin_write());
  gate.stop();
  EXPECT_FALSE(gate.begin_drop(stop));
  gate.end_write();
  EXPECT_TRUE(gate.begin_drop(stop));
}

// A second stop during the drop keeps writes refused for another drop, in either order with the task
TEST(I2SWriteGate, KeepsRefusingAfterAStopDuringTheDrop) {
  WriteGate gate;
  uint32_t first;
  uint32_t second;
  gate.open();
  gate.stop();
  ASSERT_TRUE(gate.begin_drop(first));
  gate.stop();
  gate.end_drop(first);
  gate.open();
  EXPECT_FALSE(gate.begin_write());
  ASSERT_TRUE(gate.begin_drop(second));
  gate.end_drop(second);
  EXPECT_TRUE(gate.begin_write());
  gate.end_write();
}

// A task starting with an empty buffer has nothing to drop for earlier stops
TEST(I2SWriteGate, ForgetsStopsAtStart) {
  WriteGate gate;
  EXPECT_EQ(gate.stop_count(), 0u);
  gate.stop();
  gate.stop();
  EXPECT_EQ(gate.stop_count(), 2u);
  gate.forget_stops();
  // S/PDIF compares the count across a play() call, so forgetting must not reset it
  EXPECT_EQ(gate.stop_count(), 2u);
  gate.open();
  EXPECT_TRUE(gate.begin_write());
  gate.end_write();
}

}  // namespace esphome::i2s_audio::testing
