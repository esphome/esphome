#include <gtest/gtest.h>

#include <cmath>
#include <cstring>

#include "esphome/components/hdc2010/hdc2010.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"

namespace esphome::hdc2010::testing {
namespace {

constexpr uint8_t ADDRESS = 0x40;

// Holds 26 C (0x6666) and 50 %RH (0x8000) in the data registers. When `fail` is set every read
// NACKs after leaving junk in the buffer, as a bus error part way through a transfer can;
// `fail_data` does the same for the data registers only.
class FakeBus final : public i2c::I2CBus {
 public:
  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    EXPECT_EQ(address, ADDRESS);
    if (out_size == 0)
      return i2c::ERROR_OK;  // register writes
    if (this->fail || (this->fail_data && size == 1 && data[0] <= 0x03)) {
      memset(out, 0x55, out_size);
      return i2c::ERROR_NOT_ACKNOWLEDGED;
    }
    EXPECT_EQ(size, 1u);
    EXPECT_EQ(out_size, 1u);
    out[0] = data[0] < sizeof(this->regs) ? this->regs[data[0]] : 0;
    return i2c::ERROR_OK;
  }

  bool fail{false};
  bool fail_data{false};
  uint8_t regs[0x10]{0x66, 0x66, 0x00, 0x80};
};

class HDC2010ReadTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->hdc_.set_i2c_bus(&this->bus_);
    this->hdc_.set_i2c_address(ADDRESS);
    this->hdc_.set_temperature_sensor(&this->temperature_);
    this->hdc_.set_humidity_sensor(&this->humidity_);
  }

  // update() reads the result from a 1 ms timeout; run the scheduler past it.
  void run_update_() {
    this->hdc_.update();
    delay(5);  // NOLINT
    App.scheduler.call(millis());
  }

  FakeBus bus_;
  HDC2010Component hdc_;
  sensor::Sensor temperature_;
  sensor::Sensor humidity_;
};

}  // namespace

TEST_F(HDC2010ReadTest, ValuesArePublished) {
  this->run_update_();
  EXPECT_NEAR(this->temperature_.state, 26.0f, 0.01f);
  EXPECT_NEAR(this->humidity_.state, 50.0f, 0.01f);
  EXPECT_FALSE(this->hdc_.status_has_warning());
}

// A failed read must not publish whatever was left in the buffer, and must raise the warning.
TEST_F(HDC2010ReadTest, FailedReadIsNotPublished) {
  this->bus_.fail = true;
  this->run_update_();
  EXPECT_FALSE(this->temperature_.has_state());
  EXPECT_FALSE(this->humidity_.has_state());
  EXPECT_TRUE(this->hdc_.status_has_warning());
}

// The trigger works but reading the result fails: still nothing is published.
TEST_F(HDC2010ReadTest, FailedDataReadIsNotPublished) {
  this->bus_.fail_data = true;
  this->run_update_();
  EXPECT_FALSE(this->temperature_.has_state());
  EXPECT_FALSE(this->humidity_.has_state());
  EXPECT_TRUE(this->hdc_.status_has_warning());
}

TEST_F(HDC2010ReadTest, WarningClearsOnceReadsWorkAgain) {
  this->bus_.fail = true;
  this->run_update_();
  EXPECT_TRUE(this->hdc_.status_has_warning());
  this->bus_.fail = false;
  this->run_update_();
  EXPECT_NEAR(this->temperature_.state, 26.0f, 0.01f);
  EXPECT_NEAR(this->humidity_.state, 50.0f, 0.01f);
  EXPECT_FALSE(this->hdc_.status_has_warning());
}

}  // namespace esphome::hdc2010::testing
