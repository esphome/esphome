#include <gtest/gtest.h>

#include <cstring>

#include "esphome/components/ufire_ise/ufire_ise.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"

namespace esphome::ufire_ise::testing {
namespace {

constexpr uint8_t ADDRESS = 0x3F;

// Holds 25.0 C in the temperature register and -59.2 mV (pH 8 at 25 C) in the mV register, as
// little-endian floats read one byte at a time after the register is selected. When `fail` is set
// the byte reads NACK after leaving junk in the buffer, as a bus error can.
class FakeBus final : public i2c::I2CBus {
 public:
  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    EXPECT_EQ(address, ADDRESS);
    if (out_size == 0) {
      if (size == 1) {  // register select before a read
        this->reg_ = data[0];
        this->index_ = 0;
      }
      return i2c::ERROR_OK;  // task and register writes
    }
    EXPECT_EQ(size, 0u);
    EXPECT_EQ(out_size, 1u);
    if (this->fail) {
      out[0] = 0x55;
      return i2c::ERROR_NOT_ACKNOWLEDGED;
    }
    float value;
    switch (this->reg_) {
      case REGISTER_TEMP:
        value = 25.0f;
        break;
      case REGISTER_MV:
        value = -59.2f;
        break;
      default:
        ADD_FAILURE() << "unexpected read of register " << int(this->reg_);
        return i2c::ERROR_UNKNOWN;
    }
    uint8_t bytes[4];
    memcpy(bytes, &value, 4);
    out[0] = bytes[this->index_++ % 4];
    return i2c::ERROR_OK;
  }

  bool fail{false};

 private:
  uint8_t reg_{0};
  uint8_t index_{0};
};

class UFireISEReadTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->ise_.set_i2c_bus(&this->bus_);
    this->ise_.set_i2c_address(ADDRESS);
    this->ise_.set_temperature_sensor(&this->temperature_);
    this->ise_.set_ph_sensor(&this->ph_);
  }

  // update() starts both measurements and reads them from a 1500 ms timeout; run the scheduler
  // until that timeout has fired.
  void run_update_() {
    this->ise_.update();
    for (int i = 0; i < 40; i++) {
      delay(50);  // NOLINT
      App.scheduler.call(millis());
    }
  }

  FakeBus bus_;
  UFireISEComponent ise_;
  sensor::Sensor temperature_;
  sensor::Sensor ph_;
};

}  // namespace

TEST_F(UFireISEReadTest, ValuesArePublished) {
  this->run_update_();
  EXPECT_FLOAT_EQ(this->temperature_.state, 25.0f);
  EXPECT_NEAR(this->ph_.state, 8.0f, 0.001f);
  EXPECT_FALSE(this->ise_.status_has_warning());
}

// A failed read must not publish the buffer, and must raise the warning.
TEST_F(UFireISEReadTest, FailedReadIsNotPublished) {
  this->bus_.fail = true;
  this->run_update_();
  EXPECT_FALSE(this->temperature_.has_state());
  EXPECT_FALSE(this->ph_.has_state());
  EXPECT_TRUE(this->ise_.status_has_warning());
}

TEST_F(UFireISEReadTest, WarningClearsOnceReadsWorkAgain) {
  this->bus_.fail = true;
  this->run_update_();
  EXPECT_TRUE(this->ise_.status_has_warning());
  this->bus_.fail = false;
  this->run_update_();
  EXPECT_FLOAT_EQ(this->temperature_.state, 25.0f);
  EXPECT_NEAR(this->ph_.state, 8.0f, 0.001f);
  EXPECT_FALSE(this->ise_.status_has_warning());
}

}  // namespace esphome::ufire_ise::testing
