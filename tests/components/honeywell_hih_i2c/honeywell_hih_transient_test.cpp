#include <gtest/gtest.h>

#include "esphome/components/honeywell_hih_i2c/honeywell_hih.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"

namespace esphome::honeywell_hih_i2c::testing {
namespace {

constexpr uint8_t ADDRESS = 0x27;

// 0x2000 / 16382 * 100 for humidity and 0x1000 / 16382 * 165 - 40 for temperature.
constexpr uint16_t RAW_HUMIDITY = 0x2000;
constexpr uint16_t RAW_TEMPERATURE = 0x1000;
constexpr float HUMIDITY = RAW_HUMIDITY / 16382.0f * 100.0f;
constexpr float TEMPERATURE = RAW_TEMPERATURE / 16382.0f * 165.0f - 40.0f;

class FakeBus final : public i2c::I2CBus {
 public:
  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    EXPECT_EQ(address, ADDRESS);
    if (size != 0) {
      // Measurement request.
      EXPECT_EQ(out_size, 0u);
      if (this->fail_write) {
        this->fail_write = false;
        return i2c::ERROR_NOT_ACKNOWLEDGED;
      }
      return i2c::ERROR_OK;
    }
    if (out_size == 1) {
      // Status poll from loop(). Bits 7..6 set to 01 mean the data is stale (still measuring).
      if (this->fail_status) {
        this->fail_status = false;
        return i2c::ERROR_NOT_ACKNOWLEDGED;
      }
      out[0] = this->stale ? 0x40 : 0x00;
      return i2c::ERROR_OK;
    }
    EXPECT_EQ(out_size, 4u);
    if (this->fail_data) {
      this->fail_data = false;
      return i2c::ERROR_NOT_ACKNOWLEDGED;
    }
    out[0] = RAW_HUMIDITY >> 8;
    out[1] = RAW_HUMIDITY & 0xFF;
    out[2] = (RAW_TEMPERATURE << 2) >> 8;
    out[3] = (RAW_TEMPERATURE << 2) & 0xFF;
    return i2c::ERROR_OK;
  }

  // Each fail_* flag makes the next matching transfer fail once.
  bool fail_write{false};
  bool fail_status{false};
  bool fail_data{false};
  bool stale{false};
};

class HoneywellHIHTransientTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->hih_.set_i2c_bus(&this->bus_);
    this->hih_.set_i2c_address(ADDRESS);
    this->hih_.set_temperature_sensor(&this->temperature_);
    this->hih_.set_humidity_sensor(&this->humidity_);
  }

  // update() requests a measurement and arms a 100 ms timeout; loop() polls for the result.
  void run_update_() {
    this->hih_.update();
    for (int i = 0; i < 20; i++) {
      delay(10);  // NOLINT
      this->hih_.loop();
      App.scheduler.call(millis());
    }
  }

  void expect_recovered_() {
    this->temperature_.state = NAN;
    this->humidity_.state = NAN;
    this->run_update_();
    EXPECT_FALSE(this->hih_.is_failed());
    EXPECT_FALSE(this->hih_.status_has_warning());
    EXPECT_FLOAT_EQ(this->temperature_.state, TEMPERATURE);
    EXPECT_FLOAT_EQ(this->humidity_.state, HUMIDITY);
  }

  FakeBus bus_;
  HoneywellHIComponent hih_;
  sensor::Sensor temperature_;
  sensor::Sensor humidity_;
};

}  // namespace

TEST_F(HoneywellHIHTransientTest, ValuesArePublished) { this->expect_recovered_(); }

TEST_F(HoneywellHIHTransientTest, FailedDataReadIsOnlyAWarning) {
  this->bus_.fail_data = true;
  this->run_update_();
  EXPECT_FALSE(this->hih_.is_failed());
  EXPECT_TRUE(this->hih_.status_has_warning());
  this->expect_recovered_();
}

TEST_F(HoneywellHIHTransientTest, FailedRequestIsOnlyAWarning) {
  this->bus_.fail_write = true;
  this->run_update_();
  EXPECT_FALSE(this->hih_.is_failed());
  EXPECT_TRUE(this->hih_.status_has_warning());
  EXPECT_FALSE(this->humidity_.has_state());
  this->expect_recovered_();
}

TEST_F(HoneywellHIHTransientTest, FailedStatusPollIsOnlyAWarning) {
  this->bus_.fail_status = true;
  this->run_update_();
  EXPECT_FALSE(this->hih_.is_failed());
  this->expect_recovered_();
}

TEST_F(HoneywellHIHTransientTest, MeasurementTimeoutIsOnlyAWarning) {
  this->bus_.stale = true;
  this->run_update_();
  EXPECT_FALSE(this->hih_.is_failed());
  EXPECT_TRUE(this->hih_.status_has_warning());
  EXPECT_FALSE(this->humidity_.has_state());
  this->bus_.stale = false;
  this->expect_recovered_();
}

}  // namespace esphome::honeywell_hih_i2c::testing
