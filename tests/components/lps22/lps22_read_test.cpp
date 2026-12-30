#include <gtest/gtest.h>

#include <cstring>

#include "esphome/components/lps22/lps22.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"

namespace esphome::lps22::testing {
namespace {

constexpr uint8_t ADDRESS = 0x5C;
constexpr uint8_t CTRL_REG2 = 0x11;
constexpr uint8_t STATUS = 0x27;
constexpr uint8_t PRES_OUT_XL = 0x28;
constexpr uint8_t TEMP_OUT_L = 0x2B;

// Reports both T_DA and P_DA in STATUS and holds 1013.25 hPa (4150272 = 0x3F5400 in units of
// 1/4096 hPa) in PRESS_OUT and 25.5 C (2550 = 0x09F6 in units of 0.01 C) in TEMP_OUT. When
// `fail_data` is set the output register reads NACK after leaving junk in the buffer, as a bus
// error part way through a transfer can.
class FakeBus final : public i2c::I2CBus {
 public:
  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    EXPECT_EQ(address, ADDRESS);
    if (out_size == 0)
      return i2c::ERROR_OK;  // register writes
    EXPECT_EQ(size, 1u);
    switch (data[0]) {
      case CTRL_REG2:
        out[0] = 0x10;
        return i2c::ERROR_OK;
      case STATUS:
        out[0] = 0x03;
        return i2c::ERROR_OK;
      case TEMP_OUT_L: {
        EXPECT_EQ(out_size, 2u);
        const uint8_t values[2] = {0xF6, 0x09};
        return this->answer_(out, values, out_size);
      }
      case PRES_OUT_XL: {
        EXPECT_EQ(out_size, 3u);
        const uint8_t values[3] = {0x00, 0x54, 0x3F};
        return this->answer_(out, values, out_size);
      }
      default:
        ADD_FAILURE() << "unexpected read of register " << int(data[0]);
        return i2c::ERROR_UNKNOWN;
    }
  }

  bool fail_data{false};

 private:
  i2c::ErrorCode answer_(uint8_t *out, const uint8_t *values, size_t len) const {
    if (this->fail_data) {
      memset(out, 0x55, len);
      return i2c::ERROR_NOT_ACKNOWLEDGED;
    }
    memcpy(out, values, len);
    return i2c::ERROR_OK;
  }
};

class LPS22ReadTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->lps_.set_i2c_bus(&this->bus_);
    this->lps_.set_i2c_address(ADDRESS);
    this->lps_.set_temperature_sensor(&this->temperature_);
    this->lps_.set_pressure_sensor(&this->pressure_);
  }

  // update() starts the one-shot conversion and polls STATUS from a 5 ms interval; run the
  // scheduler until that interval has read the outputs and cancelled itself.
  void run_update_() {
    this->lps_.update();
    for (int i = 0; i < 10; i++) {
      delay(10);  // NOLINT
      App.scheduler.call(millis());
    }
  }

  FakeBus bus_;
  LPS22Component lps_;
  sensor::Sensor temperature_;
  sensor::Sensor pressure_;
};

}  // namespace

TEST_F(LPS22ReadTest, ValuesArePublished) {
  this->run_update_();
  EXPECT_FLOAT_EQ(this->pressure_.state, 1013.25f);
  EXPECT_FLOAT_EQ(this->temperature_.state, 25.5f);
  EXPECT_FALSE(this->lps_.status_has_warning());
}

// A failed read of the output registers must not publish the buffer, and must raise the warning.
TEST_F(LPS22ReadTest, FailedReadIsNotPublished) {
  this->bus_.fail_data = true;
  this->run_update_();
  EXPECT_FALSE(this->pressure_.has_state());
  EXPECT_FALSE(this->temperature_.has_state());
  EXPECT_TRUE(this->lps_.status_has_warning());
}

TEST_F(LPS22ReadTest, WarningClearsOnceReadsWorkAgain) {
  this->bus_.fail_data = true;
  this->run_update_();
  EXPECT_TRUE(this->lps_.status_has_warning());
  this->bus_.fail_data = false;
  this->run_update_();
  EXPECT_FLOAT_EQ(this->pressure_.state, 1013.25f);
  EXPECT_FLOAT_EQ(this->temperature_.state, 25.5f);
  EXPECT_FALSE(this->lps_.status_has_warning());
}

}  // namespace esphome::lps22::testing
