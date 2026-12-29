#include <gtest/gtest.h>

#include <cstring>

#include "esphome/components/ade7880/ade7880.h"
#include "esphome/components/ade7880/ade7880_registers.h"

namespace esphome::ade7880::testing {
namespace {

constexpr uint8_t ADDRESS = 0x38;

// Holds 230.0 V in AVRMS (2300000 = 0x231860 in units of 0.1 mV) and 1.0 Wh in AWATTHR
// (14400 = 0x3840). When `fail` is set every read NACKs after leaving junk in the buffer, as a
// bus error part way through a transfer can.
class FakeBus final : public i2c::I2CBus {
 public:
  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    EXPECT_EQ(address, ADDRESS);
    EXPECT_EQ(size, 2u);
    EXPECT_EQ(out_size, 4u);
    uint16_t reg = (data[0] << 8) | data[1];
    if (this->fail) {
      memset(out, 0x55, out_size);
      return i2c::ERROR_NOT_ACKNOWLEDGED;
    }
    switch (reg) {
      case AVRMS: {
        const uint8_t values[4] = {0x00, 0x23, 0x18, 0x60};
        memcpy(out, values, 4);
        return i2c::ERROR_OK;
      }
      case AWATTHR: {
        const uint8_t values[4] = {0x00, 0x00, 0x38, 0x40};
        memcpy(out, values, 4);
        return i2c::ERROR_OK;
      }
      default:
        ADD_FAILURE() << "unexpected read of register " << reg;
        return i2c::ERROR_UNKNOWN;
    }
  }

  bool fail{false};
};

class ADE7880ReadTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->ade_.set_i2c_bus(&this->bus_);
    this->ade_.set_i2c_address(ADDRESS);
    this->channel_.set_voltage(&this->voltage_);
    this->channel_.set_forward_active_energy(&this->energy_);
    this->ade_.set_channel_a(&this->channel_);
  }

  FakeBus bus_;
  ADE7880 ade_;
  PowerChannel channel_;
  sensor::Sensor voltage_;
  sensor::Sensor energy_;
};

}  // namespace

TEST_F(ADE7880ReadTest, ValuesArePublished) {
  this->ade_.update();
  EXPECT_FLOAT_EQ(this->voltage_.state, 230.0f);
  EXPECT_FLOAT_EQ(this->energy_.state, 1.0f);
  EXPECT_FALSE(this->ade_.status_has_warning());
}

// A failed read must not publish the buffer, and must raise the warning.
TEST_F(ADE7880ReadTest, FailedReadIsNotPublished) {
  this->bus_.fail = true;
  this->ade_.update();
  EXPECT_FALSE(this->voltage_.has_state());
  EXPECT_FALSE(this->energy_.has_state());
  EXPECT_TRUE(this->ade_.status_has_warning());
}

// The energy total is a running sum, so a failed read must leave it as it was.
TEST_F(ADE7880ReadTest, FailedReadIsNotAddedToEnergyTotal) {
  this->ade_.update();
  this->bus_.fail = true;
  this->ade_.update();
  EXPECT_FLOAT_EQ(this->channel_.forward_active_energy_total, 1.0f);
  EXPECT_FLOAT_EQ(this->energy_.state, 1.0f);
  this->bus_.fail = false;
  this->ade_.update();
  EXPECT_FLOAT_EQ(this->energy_.state, 2.0f);
  EXPECT_FALSE(this->ade_.status_has_warning());
}

}  // namespace esphome::ade7880::testing
