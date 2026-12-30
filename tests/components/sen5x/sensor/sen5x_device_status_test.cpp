#include <gtest/gtest.h>

#include "../common.h"

namespace esphome::sen5x::testing {

// setup() leaves a warning-free component; update() reads the status, then 20 ms later the measurement
static void run_update(Fixture &f) {
  f.chip.update();
  for (int i = 0; i < 2; i++) {
    delay(20);
    App.scheduler.call(millis());
  }
}

// SEN5x datasheet 6.1.17 and 5.4: a 32-bit register, bit 4 is the fan failure
TEST(SEN5XDeviceStatusTest, FanFailureSetsTheWarning) {
  Fixture f;
  f.run_setup();
  f.bus.device_status = 1UL << 4;
  run_update(f);
  EXPECT_EQ(f.bus.last_write(0xD206), frame(0xD206, {}));
  EXPECT_TRUE(f.chip.status_has_warning());
}

// Bit 21 is in the upper word; the sensor clears it itself once the fan is back at speed
TEST(SEN5XDeviceStatusTest, WarningClearsWithTheFault) {
  Fixture f;
  f.run_setup();
  f.bus.device_status = 1UL << 21;
  run_update(f);
  EXPECT_TRUE(f.chip.status_has_warning());
  f.bus.device_status = 0;
  run_update(f);
  EXPECT_FALSE(f.chip.status_has_warning());
}

// Bit 19 (fan cleaning) is information, the other bits are reserved
TEST(SEN5XDeviceStatusTest, OtherBitsAreNotFaults) {
  Fixture f;
  f.run_setup();
  f.bus.device_status = ~((1UL << 21) | (1UL << 7) | (1UL << 6) | (1UL << 5) | (1UL << 4));
  run_update(f);
  EXPECT_FALSE(f.chip.status_has_warning());
}

// A fault is logged when it is set. A change in another fault does not log it again
TEST(SEN5XDeviceStatusTest, EachFaultIsLoggedOnceWhenItIsSet) {
  Fixture f;
  f.run_setup();
  LogCapture log;
  f.bus.device_status = 1UL << 4;
  run_update(f);
  run_update(f);
  EXPECT_EQ(log.count("Fan failure"), 1u);
  f.bus.device_status = (1UL << 4) | (1UL << 21);  // the fan speed fault joins
  run_update(f);
  EXPECT_EQ(log.count("Fan failure"), 1u);
  EXPECT_EQ(log.count("Fan speed out of range"), 1u);
  f.bus.device_status = 1UL << 4;  // the fan speed fault clears
  run_update(f);
  EXPECT_EQ(log.count("Fan failure"), 1u);
  EXPECT_TRUE(f.chip.status_has_warning());
  f.bus.device_status = (1UL << 4) | (1UL << 21);  // and comes back
  run_update(f);
  EXPECT_EQ(log.count("Fan speed out of range"), 2u);
}

// An update_interval shorter than the sequence: the next update arrives while the measurement read is pending
TEST(SEN5XDeviceStatusTest, UpdateDuringAnUpdateIsSkipped) {
  Fixture f;
  f.run_setup();
  f.chip.update();
  delay(20);
  App.scheduler.call(millis());  // reads the status, asks for the measurement
  const size_t writes = f.bus.writes.size();
  f.chip.update();
  EXPECT_EQ(f.bus.writes.size(), writes);
  delay(20);
  App.scheduler.call(millis());
  EXPECT_FALSE(f.chip.status_has_warning());
  // Leave nothing scheduled behind, also when the expectations above fail
  delay(20);
  App.scheduler.call(millis());
}

// However a transfer fails, the warning is set until the next update, which runs again
TEST(SEN5XDeviceStatusTest, FailedTransferWarnsAndDoesNotBlockLaterUpdates) {
  Fixture f;
  f.run_setup();
  for (const uint16_t cmd : {0xD206, 0x03C4}) {
    for (uint16_t *fail : {&f.bus.fail_cmd, &f.bus.fail_read}) {
      *fail = cmd;
      run_update(f);
      EXPECT_TRUE(f.chip.status_has_warning()) << "after a failure of command " << cmd;
      *fail = 0xFFFF;
      f.bus.writes.clear();
      run_update(f);
      EXPECT_EQ(f.bus.writes.size(), 2u) << "after a failure of command " << cmd;
      EXPECT_FALSE(f.chip.status_has_warning());
    }
  }
}

}  // namespace esphome::sen5x::testing
