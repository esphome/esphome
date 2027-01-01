#include <gtest/gtest.h>

#include "esphome/components/i2s_audio/speaker/write_gate.h"

namespace esphome::i2s_audio::testing {

TEST(I2SWriteGate, RefusesWritesUntilOpened) {
  WriteGate gate;
  uint32_t m;
  EXPECT_FALSE(gate.begin_write(m));
  gate.open();
  EXPECT_TRUE(gate.begin_write(m));
  gate.end_write(1, m);
}

// A write that started before the close keeps the task running
TEST(I2SWriteGate, StaysOpenWhileAWriteIsRunning) {
  WriteGate gate;
  uint32_t m;
  gate.open();
  ASSERT_TRUE(gate.begin_write(m));
  EXPECT_FALSE(gate.close_if_drained([]() { return false; }));
  gate.end_write(1, m);
  EXPECT_TRUE(gate.close_if_drained([]() { return false; }));
  EXPECT_FALSE(gate.begin_write(m));
}

// The buffer is checked after the close, so a write arriving during the check is refused, not lost
TEST(I2SWriteGate, RefusesAWriteDuringTheCheck) {
  WriteGate gate;
  uint32_t m;
  gate.open();
  bool refused = false;
  EXPECT_TRUE(gate.close_if_drained([&gate, &refused, &m]() {
    refused = !gate.begin_write(m);
    return false;
  }));
  EXPECT_TRUE(refused);
  gate.open();
  EXPECT_TRUE(gate.begin_write(m));
  gate.end_write(1, m);
  // A refused write released its count, so an empty gate still closes
  EXPECT_TRUE(gate.close_if_drained([]() { return false; }));
}

TEST(I2SWriteGate, StaysOpenWhileAudioIsBuffered) {
  WriteGate gate;
  uint32_t m;
  gate.open();
  EXPECT_FALSE(gate.close_if_drained([]() { return true; }));
  EXPECT_TRUE(gate.begin_write(m));
  gate.end_write(1, m);
}

// A stop may drop the audio buffered before it, but not a write let through after it
TEST(I2SWriteGate, KeepsAWriteAfterTheMark) {
  WriteGate gate;
  uint32_t m;
  gate.open();
  ASSERT_TRUE(gate.begin_write(m));
  gate.end_write(1, m);
  gate.mark();
  ASSERT_TRUE(gate.begin_write(m));
  gate.end_write(1, m);
  EXPECT_FALSE(gate.close_unless_written_since_mark());
  gate.mark();
  EXPECT_TRUE(gate.close_unless_written_since_mark());
}

// A write already running at the stop is old audio, even if it stores after the mark
TEST(I2SWriteGate, IgnoresAWriteThatBeganBeforeTheMark) {
  WriteGate gate;
  uint32_t m;
  gate.open();
  ASSERT_TRUE(gate.begin_write(m));
  gate.mark();
  EXPECT_FALSE(gate.close_unless_written_since_mark());
  gate.end_write(1, m);
  EXPECT_FALSE(gate.written_since_mark());
  EXPECT_FALSE(gate.reopen_if_written_since_mark());
  EXPECT_TRUE(gate.close_unless_written_since_mark());
}

// An old write ending last does not hide a new one that stored audio
TEST(I2SWriteGate, KeepsANewWriteWhenAnOldOneEndsLast) {
  WriteGate gate;
  uint32_t old_mark;
  uint32_t new_mark;
  gate.open();
  ASSERT_TRUE(gate.begin_write(old_mark));
  gate.mark();
  ASSERT_TRUE(gate.begin_write(new_mark));
  gate.end_write(1, new_mark);
  gate.end_write(1, old_mark);
  EXPECT_TRUE(gate.written_since_mark());
  EXPECT_FALSE(gate.close_unless_written_since_mark());
}

// A writer calling again right away cannot keep a stopped speaker running
TEST(I2SWriteGate, StaysClosedWhileAWriteAfterTheMarkIsRunning) {
  WriteGate gate;
  uint32_t m;
  gate.open();
  gate.mark();
  ASSERT_TRUE(gate.begin_write(m));
  EXPECT_FALSE(gate.close_unless_written_since_mark());
  EXPECT_FALSE(gate.written_since_mark());
  gate.end_write(0, m);
  EXPECT_FALSE(gate.begin_write(m));
  EXPECT_TRUE(gate.close_unless_written_since_mark());
}

TEST(I2SWriteGate, ReopensAfterARunningWriteStoresAudio) {
  WriteGate gate;
  uint32_t m;
  gate.open();
  gate.mark();
  ASSERT_TRUE(gate.begin_write(m));
  EXPECT_FALSE(gate.close_unless_written_since_mark());
  gate.end_write(1, m);
  EXPECT_FALSE(gate.close_unless_written_since_mark());
  EXPECT_TRUE(gate.begin_write(m));
  gate.end_write(1, m);
}

// One streaming caller: its first chunk stored, its next play() running at the check
TEST(I2SWriteGate, ReopensWhenAWriteStoredWhileAnotherRuns) {
  WriteGate gate;
  uint32_t m;
  gate.open();
  gate.mark();
  ASSERT_TRUE(gate.begin_write(m));
  gate.end_write(1, m);
  ASSERT_TRUE(gate.begin_write(m));
  EXPECT_FALSE(gate.close_unless_written_since_mark());
  EXPECT_TRUE(gate.reopen_if_written_since_mark());
  gate.end_write(1, m);
  EXPECT_TRUE(gate.begin_write(m));
  gate.end_write(1, m);
}

TEST(I2SWriteGate, StaysClosedWithoutAWriteSinceTheMark) {
  WriteGate gate;
  uint32_t m;
  gate.open();
  gate.mark();
  ASSERT_TRUE(gate.begin_write(m));
  EXPECT_FALSE(gate.close_unless_written_since_mark());
  EXPECT_FALSE(gate.reopen_if_written_since_mark());
  EXPECT_FALSE(gate.begin_write(m));
  gate.end_write(0, m);
}

// A write that stored nothing, such as one on a paused speaker with a full buffer, is not new audio
TEST(I2SWriteGate, IgnoresAnEmptyWriteAfterTheMark) {
  WriteGate gate;
  uint32_t m;
  gate.open();
  gate.mark();
  ASSERT_TRUE(gate.begin_write(m));
  gate.end_write(0, m);
  EXPECT_TRUE(gate.close_unless_written_since_mark());
}

// A refused write is not counted, so it cannot keep a stopped speaker running
TEST(I2SWriteGate, IgnoresARefusedWriteAfterTheMark) {
  WriteGate gate;
  uint32_t m;
  gate.mark();
  EXPECT_FALSE(gate.begin_write(m));
  EXPECT_TRUE(gate.close_unless_written_since_mark());
}

// The drop keeps exactly the bytes of writes begun after the stop
TEST(I2SWriteGate, CountsOnlyTheBytesOfWritesBegunAfterTheMark) {
  WriteGate gate;
  uint32_t old_mark;
  uint32_t new_mark;
  gate.open();
  ASSERT_TRUE(gate.begin_write(old_mark));
  gate.mark();
  ASSERT_TRUE(gate.begin_write(new_mark));
  gate.end_write(100, new_mark);
  gate.end_write(50, old_mark);
  EXPECT_EQ(gate.bytes_since_mark(), 100u);
  gate.mark();
  EXPECT_EQ(gate.bytes_since_mark(), 0u);
}

// The count stops at its limit instead of wrapping into the mark it belongs to
TEST(I2SWriteGate, SaturatesTheByteCount) {
  WriteGate gate;
  uint32_t m;
  gate.open();
  gate.mark();
  for (int i = 0; i < 3; i++) {
    ASSERT_TRUE(gate.begin_write(m));
    gate.end_write(0x800000, m);
  }
  EXPECT_EQ(gate.bytes_since_mark(), 0xFFFFFFu);
  EXPECT_TRUE(gate.written_since_mark());
}

// A drop waits until no write runs, and refuses new writes meanwhile
TEST(I2SWriteGate, ClosesForADropOnlyWithoutAWriter) {
  WriteGate gate;
  uint32_t m;
  uint32_t refused;
  gate.open();
  ASSERT_TRUE(gate.begin_write(m));
  gate.mark();
  EXPECT_FALSE(gate.close_when_no_writer());
  EXPECT_FALSE(gate.begin_write(refused));
  gate.end_write(1, m);
  EXPECT_TRUE(gate.close_when_no_writer());
  EXPECT_EQ(gate.bytes_since_mark(), 0u);
}

}  // namespace esphome::i2s_audio::testing
