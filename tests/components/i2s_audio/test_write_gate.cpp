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
TEST(I2SWriteGate, StaysOpenWhileAWriteIsRunning) {
  WriteGate gate;
  gate.open();
  ASSERT_TRUE(gate.begin_write());
  EXPECT_FALSE(gate.close_if_drained([]() { return false; }));
  gate.end_write();
  EXPECT_TRUE(gate.close_if_drained([]() { return false; }));
  EXPECT_FALSE(gate.begin_write());
}

// The buffer is checked after the close, so a write arriving during the check is refused, not lost
TEST(I2SWriteGate, RefusesAWriteDuringTheCheck) {
  WriteGate gate;
  gate.open();
  bool refused = false;
  EXPECT_TRUE(gate.close_if_drained([&gate, &refused]() {
    refused = !gate.begin_write();
    return false;
  }));
  EXPECT_TRUE(refused);
  gate.open();
  EXPECT_TRUE(gate.begin_write());
  gate.end_write();
  // A refused write released its count, so an empty gate still closes
  EXPECT_TRUE(gate.close_if_drained([]() { return false; }));
}

TEST(I2SWriteGate, StaysOpenWhileAudioIsBuffered) {
  WriteGate gate;
  gate.open();
  EXPECT_FALSE(gate.close_if_drained([]() { return true; }));
  EXPECT_TRUE(gate.begin_write());
  gate.end_write();
}

// A stop may drop the audio buffered before it, but not a write let through after it
TEST(I2SWriteGate, KeepsAWriteAfterTheMark) {
  WriteGate gate;
  gate.open();
  ASSERT_TRUE(gate.begin_write());
  gate.end_write();
  gate.mark();
  ASSERT_TRUE(gate.begin_write());
  gate.end_write();
  EXPECT_FALSE(gate.close_if_no_write_since_mark());
  gate.mark();
  EXPECT_TRUE(gate.close_if_no_write_since_mark());
}

TEST(I2SWriteGate, StaysOpenWhileAWriteAfterTheMarkIsRunning) {
  WriteGate gate;
  gate.open();
  gate.mark();
  ASSERT_TRUE(gate.begin_write());
  EXPECT_FALSE(gate.close_if_no_write_since_mark());
  gate.end_write();
}

// A refused write is not counted, so it cannot keep a stopped speaker running
TEST(I2SWriteGate, IgnoresARefusedWriteAfterTheMark) {
  WriteGate gate;
  gate.mark();
  EXPECT_FALSE(gate.begin_write());
  EXPECT_TRUE(gate.close_if_no_write_since_mark());
}

}  // namespace esphome::i2s_audio::testing
