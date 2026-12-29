#include <gtest/gtest.h>

#include <cmath>
#include <cstring>

#include "esphome/components/mpl3115a2/mpl3115a2.h"

namespace esphome::mpl3115a2::testing {
namespace {

constexpr uint8_t ADDRESS = 0x60;

// Reports new pressure data in STATUS and holds 1013.25 hPa (101325 Pa as Q18.2, 0x62F340) and
// 25.5 C (0x1980) in OUT_P/OUT_T. When `fail_data` is set the OUT_P/OUT_T read NACKs after leaving
// junk in the buffer, as a bus error part way through a transfer can.
class FakeBus final : public i2c::I2CBus {
 public:
  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    EXPECT_EQ(address, ADDRESS);
    if (out_size == 0)
      return i2c::ERROR_OK;  // register writes
    EXPECT_EQ(size, 1u);
    if (data[0] == MPL3115A2_REGISTER_STATUS && out_size == 1) {
      out[0] = MPL3115A2_REGISTER_STATUS_PDR;
      return i2c::ERROR_OK;
    }
    EXPECT_EQ(data[0], MPL3115A2_REGISTER_PRESSURE_MSB);
    EXPECT_EQ(out_size, 5u);
    if (this->fail_data) {
      memset(out, 0x55, out_size);
      return i2c::ERROR_NOT_ACKNOWLEDGED;
    }
    const uint8_t values[5] = {0x62, 0xF3, 0x40, 0x19, 0x80};
    memcpy(out, values, sizeof(values));
    return i2c::ERROR_OK;
  }

  bool fail_data{false};
};

class MPL3115A2ReadTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->mpl_.set_i2c_bus(&this->bus_);
    this->mpl_.set_i2c_address(ADDRESS);
    this->mpl_.set_temperature_sensor(&this->temperature_);
    this->mpl_.set_pressure_sensor(&this->pressure_);
  }

  FakeBus bus_;
  MPL3115A2Component mpl_;
  sensor::Sensor temperature_;
  sensor::Sensor pressure_;
};

}  // namespace

TEST_F(MPL3115A2ReadTest, ValuesArePublished) {
  this->mpl_.update();
  EXPECT_FLOAT_EQ(this->pressure_.state, 1013.25f);
  EXPECT_FLOAT_EQ(this->temperature_.state, 25.5f);
  EXPECT_FALSE(this->mpl_.status_has_warning());
}

// A failed read of the output registers must not publish the buffer, and must raise the warning.
TEST_F(MPL3115A2ReadTest, FailedReadIsNotPublished) {
  this->bus_.fail_data = true;
  this->mpl_.update();
  EXPECT_FALSE(this->pressure_.has_state());
  EXPECT_FALSE(this->temperature_.has_state());
  EXPECT_TRUE(this->mpl_.status_has_warning());
}

TEST_F(MPL3115A2ReadTest, WarningClearsOnceReadsWorkAgain) {
  this->bus_.fail_data = true;
  this->mpl_.update();
  EXPECT_TRUE(this->mpl_.status_has_warning());
  this->bus_.fail_data = false;
  this->mpl_.update();
  EXPECT_FLOAT_EQ(this->pressure_.state, 1013.25f);
  EXPECT_FLOAT_EQ(this->temperature_.state, 25.5f);
  EXPECT_FALSE(this->mpl_.status_has_warning());
}

}  // namespace esphome::mpl3115a2::testing
