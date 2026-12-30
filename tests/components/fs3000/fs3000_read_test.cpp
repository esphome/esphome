#include <gtest/gtest.h>

#include <cstring>

#include "esphome/components/fs3000/fs3000.h"

namespace esphome::fs3000::testing {
namespace {

constexpr uint8_t ADDRESS = 0x28;

// Answers the 5 byte read with the frame in `frame`: checksum, flow data high byte, flow data low
// byte and the two generic checksum bytes.
class FakeBus final : public i2c::I2CBus {
 public:
  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    EXPECT_EQ(address, ADDRESS);
    EXPECT_EQ(size, 0u);
    EXPECT_EQ(out_size, sizeof(this->frame));
    memcpy(out, this->frame, out_size);
    return i2c::ERROR_OK;
  }

  // Fills in the checksum so that the five bytes sum to 0 modulo 256.
  void set_flow_bytes(uint8_t high, uint8_t low) {
    this->frame[1] = high;
    this->frame[2] = low;
    this->frame[0] = static_cast<uint8_t>(0x100 - ((high + low) & 0xFF));
  }

  uint8_t frame[5]{};
};

class FS3000ReadTest : public ::testing::Test {
 protected:
  void start_(FS3000Model model) {
    this->fs_.set_i2c_bus(&this->bus_);
    this->fs_.set_i2c_address(ADDRESS);
    this->fs_.set_model(model);
    this->fs_.setup();
  }

  FakeBus bus_;
  FS3000Component fs_;
};

}  // namespace

// 2066 counts is the 3.00 m/s point of the FS3000-1005 table.
TEST_F(FS3000ReadTest, ReadingIsConverted) {
  this->start_(FIVE);
  this->bus_.set_flow_bytes(0x08, 0x12);
  this->fs_.update();
  EXPECT_FLOAT_EQ(this->fs_.state, 3.0f);
  EXPECT_FALSE(this->fs_.status_has_warning());
}

// Only the low four bits of the high byte are flow data (datasheet section 5.2), so the upper
// four bits must not turn 2066 counts into a reading past the top of the table.
TEST_F(FS3000ReadTest, UpperBitsOfHighByteAreIgnored1005) {
  this->start_(FIVE);
  this->bus_.set_flow_bytes(0xF8, 0x12);
  this->fs_.update();
  EXPECT_FLOAT_EQ(this->fs_.state, 3.0f);
}

// 2187 counts is the 5.00 m/s point of the FS3000-1015 table.
TEST_F(FS3000ReadTest, UpperBitsOfHighByteAreIgnored1015) {
  this->start_(FIFTEEN);
  this->bus_.set_flow_bytes(0x58, 0x8B);
  this->fs_.update();
  EXPECT_FLOAT_EQ(this->fs_.state, 5.0f);
}

}  // namespace esphome::fs3000::testing
