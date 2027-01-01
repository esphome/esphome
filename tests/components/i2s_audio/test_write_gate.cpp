#include <gtest/gtest.h>

#include "esphome/components/i2s_audio/speaker/write_gate.h"

namespace esphome::i2s_audio::testing {

TEST(I2SWriteGate, RefusesWritesUntilOpened) {
  WriteGate gate;
  EXPECT_FALSE(gate.begin_write());
  gate.open();
  EXPECT_TRUE(gate.begin_write());
  gate.end_write(1);
}

// A write that started before the close keeps the task running
TEST(I2SWriteGate, StaysOpenWhileAWriteIsRunning) {
  WriteGate gate;
  gate.open();
  ASSERT_TRUE(gate.begin_write());
  EXPECT_FALSE(gate.close_if_drained([]() { return false; }));
  gate.end_write(1);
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
  gate.end_write(1);
  // A refused write released its count, so an empty gate still closes
  EXPECT_TRUE(gate.close_if_drained([]() { return false; }));
}

TEST(I2SWriteGate, StaysOpenWhileAudioIsBuffered) {
  WriteGate gate;
  gate.open();
  EXPECT_FALSE(gate.close_if_drained([]() { return true; }));
  EXPECT_TRUE(gate.begin_write());
  gate.end_write(1);
}

// A stop may drop the audio buffered before it, but not a write let through after it
TEST(I2SWriteGate, KeepsAWriteAfterTheMark) {
  WriteGate gate;
  gate.open();
  ASSERT_TRUE(gate.begin_write());
  gate.end_write(1);
  gate.mark();
  ASSERT_TRUE(gate.begin_write());
  gate.end_write(1);
  EXPECT_FALSE(gate.close_unless_written_since_mark());
  gate.mark();
  EXPECT_TRUE(gate.close_unless_written_since_mark());
}

// A writer calling again right away cannot keep a stopped speaker running
TEST(I2SWriteGate, StaysClosedWhileAWriteAfterTheMarkIsRunning) {
  WriteGate gate;
  gate.open();
  gate.mark();
  ASSERT_TRUE(gate.begin_write());
  EXPECT_FALSE(gate.close_unless_written_since_mark());
  EXPECT_FALSE(gate.written_since_mark());
  gate.end_write(0);
  EXPECT_FALSE(gate.begin_write());
  EXPECT_TRUE(gate.close_unless_written_since_mark());
}

TEST(I2SWriteGate, ReopensAfterARunningWriteStoresAudio) {
  WriteGate gate;
  gate.open();
  gate.mark();
  ASSERT_TRUE(gate.begin_write());
  EXPECT_FALSE(gate.close_unless_written_since_mark());
  gate.end_write(1);
  EXPECT_FALSE(gate.close_unless_written_since_mark());
  EXPECT_TRUE(gate.begin_write());
  gate.end_write(1);
}

// One streaming caller: its first chunk stored, its next play() running at the check
TEST(I2SWriteGate, ReopensWhenAWriteStoredWhileAnotherRuns) {
  WriteGate gate;
  gate.open();
  gate.mark();
  ASSERT_TRUE(gate.begin_write());
  gate.end_write(1);
  ASSERT_TRUE(gate.begin_write());
  EXPECT_FALSE(gate.close_unless_written_since_mark());
  EXPECT_TRUE(gate.reopen_if_written_since_mark());
  gate.end_write(1);
  EXPECT_TRUE(gate.begin_write());
  gate.end_write(1);
}

TEST(I2SWriteGate, StaysClosedWithoutAWriteSinceTheMark) {
  WriteGate gate;
  gate.open();
  gate.mark();
  ASSERT_TRUE(gate.begin_write());
  EXPECT_FALSE(gate.close_unless_written_since_mark());
  EXPECT_FALSE(gate.reopen_if_written_since_mark());
  EXPECT_FALSE(gate.begin_write());
  gate.end_write(0);
}

// A write that stored nothing, such as one on a paused speaker with a full buffer, is not new audio
TEST(I2SWriteGate, IgnoresAnEmptyWriteAfterTheMark) {
  WriteGate gate;
  gate.open();
  gate.mark();
  ASSERT_TRUE(gate.begin_write());
  gate.end_write(0);
  EXPECT_TRUE(gate.close_unless_written_since_mark());
}

// A refused write is not counted, so it cannot keep a stopped speaker running
TEST(I2SWriteGate, IgnoresARefusedWriteAfterTheMark) {
  WriteGate gate;
  gate.mark();
  EXPECT_FALSE(gate.begin_write());
  EXPECT_TRUE(gate.close_unless_written_since_mark());
}

}  // namespace esphome::i2s_audio::testing
