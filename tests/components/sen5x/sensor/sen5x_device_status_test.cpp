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

}  // namespace esphome::sen5x::testing
