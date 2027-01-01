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

TEST(I2SWriteGate, StaysOpenWhileAudioIsBuffered) {
  WriteGate gate;
  gate.open();
  EXPECT_FALSE(gate.close_if_drained([]() { return true; }));
  EXPECT_TRUE(gate.begin_write());
  gate.end_write();
}

}  // namespace esphome::i2s_audio::testing
