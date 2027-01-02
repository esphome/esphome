#include <gtest/gtest.h>

#include <cmath>

#include "esphome/components/nau7802/nau7802.h"

namespace esphome::nau7802::testing {
namespace {

constexpr uint8_t ADDRESS = 0x2A;
constexpr uint8_t PU_CTRL_REG = 0x00;
constexpr uint8_t PU_CTRL_CYCLE_READY = 0x20;
constexpr uint8_t ADCO_B2_REG = 0x12;

// Register file with a conversion ready; NACKs reads of the ADC result when `fail_adc` is set.
class FakeBus final : public i2c::I2CBus {
 public:
  FakeBus() {
    this->regs[PU_CTRL_REG] = PU_CTRL_CYCLE_READY;
    this->regs[ADCO_B2_REG] = 0xFF;
    this->regs[ADCO_B2_REG + 1] = 0xFF;
    this->regs[ADCO_B2_REG + 2] = 0xFE;
  }

  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    EXPECT_EQ(address, ADDRESS);
    if (size == 0)
      return i2c::ERROR_OK;
    uint8_t reg = data[0];
    if (out_size == 0) {
      for (size_t i = 1; i < size; i++)
        this->regs[(reg + i - 1) & 0x1F] = data[i];
      return i2c::ERROR_OK;
    }
    if (this->fail_adc && reg == ADCO_B2_REG)
      return i2c::ERROR_NOT_ACKNOWLEDGED;
    for (size_t i = 0; i < out_size; i++)
      out[i] = this->regs[(reg + i) & 0x1F];
    return i2c::ERROR_OK;
  }

  uint8_t regs[32]{};
  bool fail_adc{false};
};

class NAU7802ReadTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->sensor_.set_i2c_bus(&this->bus_);
    this->sensor_.set_i2c_address(ADDRESS);
  }

  FakeBus bus_;
  NAU7802Sensor sensor_;
};

}  // namespace

TEST_F(NAU7802ReadTest, ValueIsPublished) {
  this->sensor_.update();
  EXPECT_FLOAT_EQ(this->sensor_.state, -2.0f);
  EXPECT_FALSE(this->sensor_.status_has_warning());
}

// A failed read of the conversion result must not publish whatever was left in the buffer.
TEST_F(NAU7802ReadTest, FailedReadIsNotPublished) {
  this->bus_.fail_adc = true;
  this->sensor_.update();
  EXPECT_TRUE(std::isnan(this->sensor_.state));
  EXPECT_FALSE(this->sensor_.has_state());
  EXPECT_TRUE(this->sensor_.status_has_warning());
}

TEST_F(NAU7802ReadTest, WarningClearsOnceReadsWorkAgain) {
  this->bus_.fail_adc = true;
  this->sensor_.update();
  EXPECT_TRUE(this->sensor_.status_has_warning());
  this->bus_.fail_adc = false;
  this->sensor_.update();
  EXPECT_FLOAT_EQ(this->sensor_.state, -2.0f);
  EXPECT_FALSE(this->sensor_.status_has_warning());
}

TEST_F(NAU7802ReadTest, NoConversionReadyIsNotPublished) {
  this->bus_.regs[PU_CTRL_REG] = 0;
  this->sensor_.update();
  EXPECT_FALSE(this->sensor_.has_state());
  EXPECT_TRUE(this->sensor_.status_has_warning());
}

}  // namespace esphome::nau7802::testing
