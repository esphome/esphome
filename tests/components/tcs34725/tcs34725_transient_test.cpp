#include <gtest/gtest.h>

#include "esphome/components/tcs34725/tcs34725.h"

namespace esphome::tcs34725::testing {
namespace {

constexpr uint8_t ADDRESS = 0x29;
constexpr uint8_t REG_ATIME = 0x81;
constexpr uint8_t REG_CONTROL = 0x8F;
constexpr uint8_t REG_CRGBDATAL = 0x94;

class FakeBus final : public i2c::I2CBus {
 public:
  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    EXPECT_EQ(address, ADDRESS);
    if (out_size != 0) {
      EXPECT_EQ(size, 1u);
      EXPECT_EQ(data[0], REG_CRGBDATAL);
      EXPECT_EQ(out_size, 8u);
      // A dim scene: clear, red, green and blue counts, little endian.
      const uint16_t raw[4] = {100, 40, 30, 20};
      for (int i = 0; i < 4; i++) {
        out[2 * i] = raw[i] & 0xFF;
        out[2 * i + 1] = raw[i] >> 8;
      }
      return i2c::ERROR_OK;
    }
    EXPECT_EQ(size, 2u);
    if (data[0] == REG_ATIME) {
      if (this->fail_atime) {
        this->fail_atime = false;
        return i2c::ERROR_NOT_ACKNOWLEDGED;
      }
      this->atime = data[1];
    } else if (data[0] == REG_CONTROL) {
      if (this->fail_control) {
        this->fail_control = false;
        return i2c::ERROR_NOT_ACKNOWLEDGED;
      }
      this->control = data[1];
    }
    return i2c::ERROR_OK;
  }

  // Each flag makes the next write of that register fail once.
  bool fail_atime{false};
  bool fail_control{false};
  // Register values the chip holds.
  uint8_t atime{0xC0};
  uint8_t control{0x00};
};

class TCS34725TransientTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->tcs_.set_i2c_bus(&this->bus_);
    this->tcs_.set_i2c_address(ADDRESS);
    this->tcs_.set_clear_channel_sensor(&this->clear_);
    this->tcs_.set_integration_time(TCS34725_INTEGRATION_TIME_AUTO);
    this->tcs_.set_gain(TCS34725_GAIN_1X);
  }

  void run_update_() {
    this->clear_.state = NAN;
    this->tcs_.update();
    EXPECT_FALSE(std::isnan(this->clear_.state));
  }

  FakeBus bus_;
  TCS34725Component tcs_;
  sensor::Sensor clear_;
};

}  // namespace

// Auto gain raises the integration time to the maximum, then the gain one step per update.
TEST_F(TCS34725TransientTest, AutoGainSteps) {
  this->run_update_();
  EXPECT_EQ(this->bus_.atime, 0x00);
  EXPECT_EQ(this->bus_.control, 0x00);
  this->run_update_();
  EXPECT_EQ(this->bus_.control, 0x01);
  EXPECT_FALSE(this->tcs_.status_has_warning());
}

// A failed timing write must not disable the sensor until reboot.
TEST_F(TCS34725TransientTest, FailedTimingWriteIsOnlyAWarning) {
  this->bus_.fail_atime = true;
  this->run_update_();
  EXPECT_FALSE(this->tcs_.is_failed());
  EXPECT_TRUE(this->tcs_.status_has_warning());
  EXPECT_EQ(this->bus_.atime, 0xC0);

  this->run_update_();
  EXPECT_FALSE(this->tcs_.is_failed());
  EXPECT_FALSE(this->tcs_.status_has_warning());
  EXPECT_EQ(this->bus_.atime, 0x00);
}

// After a failed gain write the driver keeps the gain the chip still has, so the next
// update steps from there instead of skipping a gain step.
TEST_F(TCS34725TransientTest, FailedGainWriteKeepsCacheInStep) {
  this->run_update_();
  this->bus_.fail_control = true;
  this->run_update_();
  EXPECT_FALSE(this->tcs_.is_failed());
  EXPECT_TRUE(this->tcs_.status_has_warning());
  EXPECT_EQ(this->bus_.control, 0x00);

  this->run_update_();
  EXPECT_FALSE(this->tcs_.is_failed());
  EXPECT_FALSE(this->tcs_.status_has_warning());
  EXPECT_EQ(this->bus_.control, 0x01);
}

}  // namespace esphome::tcs34725::testing
