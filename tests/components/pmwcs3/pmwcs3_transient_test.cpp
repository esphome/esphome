#include <gtest/gtest.h>

#include "esphome/components/pmwcs3/pmwcs3.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"

namespace esphome::pmwcs3::testing {
namespace {

constexpr uint8_t ADDRESS = 0x63;
constexpr uint8_t REG_READ_START = 0x01;
constexpr uint8_t REG_GET_DATA = 0x09;

// Little endian e25, ec, temperature and vwc words.
constexpr uint16_t RAW[4] = {250, 1234, 2150, 456};

class FakeBus final : public i2c::I2CBus {
 public:
  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    EXPECT_EQ(address, ADDRESS);
    EXPECT_EQ(size, 1u);
    if (out_size == 0) {
      EXPECT_EQ(data[0], REG_READ_START);
      if (this->fail_start) {
        this->fail_start = false;
        return i2c::ERROR_NOT_ACKNOWLEDGED;
      }
      return i2c::ERROR_OK;
    }
    EXPECT_EQ(data[0], REG_GET_DATA);
    EXPECT_EQ(out_size, 8u);
    if (this->fail_data) {
      this->fail_data = false;
      return i2c::ERROR_NOT_ACKNOWLEDGED;
    }
    for (int i = 0; i < 4; i++) {
      out[2 * i] = RAW[i] & 0xFF;
      out[2 * i + 1] = RAW[i] >> 8;
    }
    return i2c::ERROR_OK;
  }

  // Each flag makes the next matching transfer fail once.
  bool fail_start{false};
  bool fail_data{false};
};

class PMWCS3TransientTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->pm_.set_i2c_bus(&this->bus_);
    this->pm_.set_i2c_address(ADDRESS);
    this->pm_.set_e25_sensor(&this->e25_);
    this->pm_.set_ec_sensor(&this->ec_);
    this->pm_.set_temperature_sensor(&this->temperature_);
    this->pm_.set_vwc_sensor(&this->vwc_);
  }

  // update() starts a reading and fetches the result from an 80 ms timeout; run the scheduler
  // until that timeout has fired.
  void run_update_() {
    this->pm_.update();
    for (int i = 0; i < 15; i++) {
      delay(10);  // NOLINT
      App.scheduler.call(millis());
    }
  }

  void expect_recovered_() {
    this->temperature_.state = NAN;
    this->vwc_.state = NAN;
    this->run_update_();
    EXPECT_FALSE(this->pm_.is_failed());
    EXPECT_FALSE(this->pm_.status_has_warning());
    EXPECT_FLOAT_EQ(this->e25_.state, 2.5f);
    EXPECT_FLOAT_EQ(this->ec_.state, 123.4f);
    EXPECT_FLOAT_EQ(this->temperature_.state, 21.5f);
    EXPECT_FLOAT_EQ(this->vwc_.state, 45.6f);
  }

  FakeBus bus_;
  PMWCS3Component pm_;
  sensor::Sensor e25_;
  sensor::Sensor ec_;
  sensor::Sensor temperature_;
  sensor::Sensor vwc_;
};

}  // namespace

TEST_F(PMWCS3TransientTest, ValuesArePublished) { this->expect_recovered_(); }

// One failed data read must not disable the sensor until reboot.
TEST_F(PMWCS3TransientTest, FailedDataReadIsOnlyAWarning) {
  this->bus_.fail_data = true;
  this->run_update_();
  EXPECT_FALSE(this->pm_.is_failed());
  EXPECT_TRUE(this->pm_.status_has_warning());
  EXPECT_FALSE(this->vwc_.has_state());
  this->expect_recovered_();
}

// The warning set by a failed start command clears once a reading succeeds.
TEST_F(PMWCS3TransientTest, FailedStartWarningClears) {
  this->bus_.fail_start = true;
  this->run_update_();
  EXPECT_TRUE(this->pm_.status_has_warning());
  EXPECT_FALSE(this->vwc_.has_state());
  this->expect_recovered_();
}

}  // namespace esphome::pmwcs3::testing
