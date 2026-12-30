#include <gtest/gtest.h>

#include <cstring>

#include "esphome/components/ufire_ec/ufire_ec.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"

namespace esphome::ufire_ec::testing {
namespace {

constexpr uint8_t ADDRESS = 0x3C;

// Holds 21.5 C in the temperature register and 1.25 mS in the EC register, as little-endian floats
// read one byte at a time after the register is selected. When `fail` is set the byte reads NACK
// after leaving junk in the buffer, as a bus error can.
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
        value = 21.5f;
        break;
      case REGISTER_MS:
        value = 1.25f;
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

class UFireECReadTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->ec_.set_i2c_bus(&this->bus_);
    this->ec_.set_i2c_address(ADDRESS);
    this->ec_.set_temperature_sensor(&this->temperature_);
    this->ec_.set_ec_sensor(&this->conductivity_);
  }

  // update() starts both measurements and reads them from a 1500 ms timeout; run the scheduler
  // until that timeout has fired.
  void run_update_() {
    this->ec_.update();
    for (int i = 0; i < 40; i++) {
      delay(50);  // NOLINT
      App.scheduler.call(millis());
    }
  }

  FakeBus bus_;
  UFireECComponent ec_;
  sensor::Sensor temperature_;
  sensor::Sensor conductivity_;
};

}  // namespace

TEST_F(UFireECReadTest, ValuesArePublished) {
  this->run_update_();
  EXPECT_FLOAT_EQ(this->temperature_.state, 21.5f);
  EXPECT_FLOAT_EQ(this->conductivity_.state, 1.25f);
  EXPECT_FALSE(this->ec_.status_has_warning());
}

// A failed read must not publish the buffer, and must raise the warning.
TEST_F(UFireECReadTest, FailedReadIsNotPublished) {
  this->bus_.fail = true;
  this->run_update_();
  EXPECT_FALSE(this->temperature_.has_state());
  EXPECT_FALSE(this->conductivity_.has_state());
  EXPECT_TRUE(this->ec_.status_has_warning());
}

TEST_F(UFireECReadTest, WarningClearsOnceReadsWorkAgain) {
  this->bus_.fail = true;
  this->run_update_();
  EXPECT_TRUE(this->ec_.status_has_warning());
  this->bus_.fail = false;
  this->run_update_();
  EXPECT_FLOAT_EQ(this->temperature_.state, 21.5f);
  EXPECT_FLOAT_EQ(this->conductivity_.state, 1.25f);
  EXPECT_FALSE(this->ec_.status_has_warning());
}

}  // namespace esphome::ufire_ec::testing
