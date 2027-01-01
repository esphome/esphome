#include <gtest/gtest.h>

#include <cmath>

#include "esphome/components/sen0321/sen0321.h"

namespace esphome::sen0321_sensor::testing {
namespace {

constexpr uint8_t ADDRESS = 0x73;

// Returns 42 ppb from the automatic-mode data registers, or NACKs every read when `fail` is set.
class FakeBus final : public i2c::I2CBus {
 public:
  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    EXPECT_EQ(address, ADDRESS);
    if (this->fail)
      return i2c::ERROR_NOT_ACKNOWLEDGED;
    if (size == 1 && data[0] == SENSOR_AUTO_READ_REG && out_size == 2) {
      out[0] = 0x00;
      out[1] = 0x2A;
    }
    return i2c::ERROR_OK;
  }

  bool fail{false};
};

class Sen0321ReadTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->sensor_.set_i2c_bus(&this->bus_);
    this->sensor_.set_i2c_address(ADDRESS);
  }

  FakeBus bus_;
  Sen0321Sensor sensor_;
};

}  // namespace

TEST_F(Sen0321ReadTest, ValueIsPublished) {
  this->sensor_.update();
  EXPECT_FLOAT_EQ(this->sensor_.state, 42.0f);
  EXPECT_FALSE(this->sensor_.status_has_warning());
}

// A failed read must not publish whatever was left in the buffer, and must raise the warning.
TEST_F(Sen0321ReadTest, FailedReadIsNotPublished) {
  this->bus_.fail = true;
  this->sensor_.update();
  EXPECT_TRUE(std::isnan(this->sensor_.state));
  EXPECT_FALSE(this->sensor_.has_state());
  EXPECT_TRUE(this->sensor_.status_has_warning());
}

TEST_F(Sen0321ReadTest, WarningClearsOnceReadsWorkAgain) {
  this->bus_.fail = true;
  this->sensor_.update();
  EXPECT_TRUE(this->sensor_.status_has_warning());
  this->bus_.fail = false;
  this->sensor_.update();
  EXPECT_FLOAT_EQ(this->sensor_.state, 42.0f);
  EXPECT_FALSE(this->sensor_.status_has_warning());
}

}  // namespace esphome::sen0321_sensor::testing
