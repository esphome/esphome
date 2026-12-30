#include <gtest/gtest.h>

#include "../common.h"

namespace esphome::sps30::testing {

// SPS30 datasheet 6.3.8: the interval [s] is a big-endian unsigned 32-bit value, two words with a CRC each
TEST(SPS30AutoCleaningIntervalTest, WritesSecondsAsTwoWords) {
  Fixture f;
  f.chip.set_auto_cleaning_interval(604800);  // 0x00093A80, one week
  f.run_setup();
  EXPECT_EQ(f.bus.last_write(0x8004), frame(0x8004, {0x0009, 0x3A80}));
}

TEST(SPS30AutoCleaningIntervalTest, ReadsIntervalWhenNotConfigured) {
  Fixture f;
  f.run_setup();
  EXPECT_EQ(f.bus.last_write(0x8004), frame(0x8004, {}));
}

TEST(SPS30AutoCleaningIntervalTest, FailedWriteLogsWarningWithErrorCode) {
  Fixture f;
  f.bus.fail_cmd = 0x8004;
  f.chip.set_auto_cleaning_interval(604800);
  LogCapture log;
  f.run_setup();
  EXPECT_TRUE(log.contains("Failed to set auto cleaning interval (2)"));  // i2c::ERROR_NOT_ACKNOWLEDGED
}

}  // namespace esphome::sps30::testing
