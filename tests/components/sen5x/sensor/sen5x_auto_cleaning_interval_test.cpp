#include <gtest/gtest.h>

#include "../common.h"

namespace esphome::sen5x::testing {

// SEN5x datasheet 6.1.13: the interval [s] is a big-endian unsigned 32-bit value, two words with a CRC each
TEST(SEN5XAutoCleaningIntervalTest, WritesSecondsAsTwoWords) {
  Fixture f;
  f.chip.set_auto_cleaning_interval(604800);  // 0x00093A80, one week
  f.run_setup();
  EXPECT_EQ(f.bus.last_write(0x8004), frame(0x8004, {0x0009, 0x3A80}));
}

TEST(SEN5XAutoCleaningIntervalTest, ReadsIntervalWhenNotConfigured) {
  Fixture f;
  f.run_setup();
  EXPECT_EQ(f.bus.last_write(0x8004), frame(0x8004, {}));
}

TEST(SEN5XAutoCleaningIntervalTest, FailedWriteSetsWarning) {
  Fixture f;
  f.bus.fail_cmd = 0x8004;
  f.chip.set_auto_cleaning_interval(604800);
  f.run_setup();
  EXPECT_TRUE(f.chip.status_has_warning());
}

// The interval was not applied, so dump_config must not show it
TEST(SEN5XAutoCleaningIntervalTest, FailedWriteOmitsIntervalFromDumpConfig) {
  Fixture f;
  f.bus.fail_cmd = 0x8004;
  f.chip.set_auto_cleaning_interval(604800);
  f.run_setup();
  LogCapture log;
  f.chip.dump_config();
  EXPECT_TRUE(log.contains("SEN5X:"));
  EXPECT_FALSE(log.contains("Auto cleaning interval"));
}

}  // namespace esphome::sen5x::testing
