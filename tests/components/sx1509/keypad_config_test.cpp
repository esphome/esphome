#include <gtest/gtest.h>

#include "esphome/components/sx1509/sx1509.h"

#include "common.h"

namespace esphome::sx1509::testing {

class SX1509KeypadConfigTest : public ::testing::Test {
 protected:
  RegisterBus bus_;
  SX1509Component chip_;

  uint8_t key_config_1_(uint16_t sleep_time, uint8_t scan_time) {
    this->chip_.set_i2c_bus(&this->bus_);
    this->chip_.set_rows_cols(2, 2);
    this->chip_.set_sleep_time(sleep_time);
    this->chip_.set_scan_time(scan_time);
    this->chip_.set_debounce_time(1);
    this->chip_.setup();
    return this->bus_.registers[REG_KEY_CONFIG_1];
  }
};

// RegKeyConfig1: bit 7 reserved, bits 6:4 auto sleep time (001 = 128 ms ... 111 = 8 s), bit 3 unused,
// bits 2:0 scan time per row (000 = 1 ms ... 111 = 128 ms)

TEST_F(SX1509KeypadConfigTest, MinimumSleepTime) { EXPECT_EQ(this->key_config_1_(128, 1), 0b0001'0000); }

TEST_F(SX1509KeypadConfigTest, MaximumSleepTime) { EXPECT_EQ(this->key_config_1_(8192, 1), 0b0111'0000); }

TEST_F(SX1509KeypadConfigTest, SleepTimeOfOneSecond) { EXPECT_EQ(this->key_config_1_(1024, 4), 0b0100'0010); }

TEST_F(SX1509KeypadConfigTest, SleepTimeBetweenStepsKeepsScanTime) {
  // 300 ms rounds down to 256 ms; its low bits must not reach the scan time field
  EXPECT_EQ(this->key_config_1_(300, 1), 0b0010'0000);
}

}  // namespace esphome::sx1509::testing
