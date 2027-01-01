#include <gtest/gtest.h>

#include "../common.h"

namespace esphome::sen5x::testing {

// setup() leaves a warning-free component; update() reads the status, then 20 ms later the measurement
static void run_update_steps(Fixture &f) {
  for (int i = 0; i < 2; i++) {
    delay(20);
    App.scheduler.call(millis());
  }
}

static void run_update(Fixture &f) {
  f.chip.update();
  run_update_steps(f);
}

struct FaultCase {
  uint8_t bit;
  const char *message;
};

class SEN5XFaultTest : public ::testing::TestWithParam<FaultCase> {};

// SEN5x datasheet 6.1.17 and 5.4: a 32-bit register. Each fault sets the warning and is logged; the warning
// clears with the fault, as bit 21 in the upper word does once the fan is back at speed.
TEST_P(SEN5XFaultTest, FaultSetsTheWarningUntilItClears) {
  Fixture f;
  f.run_setup();
  LogCapture log;
  f.bus.device_status = 1UL << GetParam().bit;
  run_update(f);
  EXPECT_EQ(f.bus.last_write(0xD206), frame(0xD206, {}));
  EXPECT_TRUE(f.chip.status_has_warning());
  EXPECT_EQ(log.count(GetParam().message), 1u);
  f.bus.device_status = 0;
  run_update(f);
  EXPECT_FALSE(f.chip.status_has_warning());
}

INSTANTIATE_TEST_SUITE_P(Faults, SEN5XFaultTest,
                         ::testing::Values(FaultCase{4, "Fan failure"}, FaultCase{21, "Fan speed out of range"},
                                           FaultCase{5, "Laser failure"}, FaultCase{7, "Gas sensor error"},
                                           FaultCase{6, "RH/T sensor communication error"}));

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
// and starts over, so no read gets the answer to another command
TEST(SEN5XDeviceStatusTest, UpdateDuringAnUpdateStartsOver) {
  Fixture f;
  f.run_setup();
  LogCapture log;
  f.chip.update();
  delay(20);
  App.scheduler.call(millis());  // reads the status, asks for the measurement
  const size_t writes = f.bus.writes.size();
  f.chip.update();
  ASSERT_EQ(f.bus.writes.size(), writes + 1);
  EXPECT_EQ(f.bus.writes.back(), frame(0xD206, {}));
  run_update_steps(f);
  EXPECT_EQ(f.bus.writes.size(), writes + 2);  // the status read is followed by one measurement request
  EXPECT_FALSE(log.contains("error"));
  EXPECT_FALSE(log.contains("failed"));
  EXPECT_FALSE(f.chip.status_has_warning());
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
      *fail = 0;
      f.bus.writes.clear();
      run_update(f);
      EXPECT_EQ(f.bus.writes.size(), 2u) << "after a failure of command " << cmd;
      EXPECT_FALSE(f.chip.status_has_warning());
    }
  }
}

}  // namespace esphome::sen5x::testing
