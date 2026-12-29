#include <gtest/gtest.h>

#include <cstring>

#include "esphome/components/pm2005/pm2005.h"

namespace esphome::pm2005::testing {
namespace {

constexpr uint8_t ADDRESS = 0x28;
constexpr uint8_t DETECTING_COMPLETED = 0x80;
constexpr uint8_t MALFUNCTION = 0x02;

// Answers each 12 byte read with a PM2005 frame: status at index 3, then PM1.0, PM2.5 and PM10
// as big endian words at indexes 4, 6 and 8.
class FakeBus final : public i2c::I2CBus {
 public:
  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    EXPECT_EQ(address, ADDRESS);
    EXPECT_EQ(size, 0u);
    EXPECT_EQ(out_size, 12u);
    uint8_t frame[12] = {};
    frame[3] = this->status;
    frame[5] = this->pm1;
    frame[7] = this->pm25;
    frame[9] = this->pm10;
    frame[11] = 3;  // continuous measuring mode
    memcpy(out, frame, out_size);
    return i2c::ERROR_OK;
  }

  uint8_t status{DETECTING_COMPLETED};
  uint8_t pm1{0};
  uint8_t pm25{0};
  uint8_t pm10{0};
};

class PM2005UpdateTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->pm_.set_i2c_bus(&this->bus_);
    this->pm_.set_i2c_address(ADDRESS);
    this->pm_.set_pm_1_0_sensor(&this->pm1_);
    this->pm_.set_pm_2_5_sensor(&this->pm25_);
    this->pm_.set_pm_10_0_sensor(&this->pm10_);
    this->pm_.setup();
  }

  void set_values_(uint8_t pm1, uint8_t pm25, uint8_t pm10) {
    this->bus_.pm1 = pm1;
    this->bus_.pm25 = pm25;
    this->bus_.pm10 = pm10;
  }

  FakeBus bus_;
  PM2005Component pm_;
  sensor::Sensor pm1_;
  sensor::Sensor pm25_;
  sensor::Sensor pm10_;
};

}  // namespace

TEST_F(PM2005UpdateTest, CompletedReadingIsPublished) {
  this->set_values_(5, 8, 12);
  this->pm_.update();
  EXPECT_FLOAT_EQ(this->pm1_.state, 5.0f);
  EXPECT_FLOAT_EQ(this->pm25_.state, 8.0f);
  EXPECT_FLOAT_EQ(this->pm10_.state, 12.0f);
}

// The status byte stays at "detecting completed" while the sensor keeps measuring, so every
// update must publish the new values, not only the first one after a status change.
TEST_F(PM2005UpdateTest, NewValuesArePublishedWhileStatusStaysCompleted) {
  this->set_values_(5, 8, 12);
  this->pm_.update();
  this->set_values_(20, 31, 42);
  this->pm_.update();
  EXPECT_FLOAT_EQ(this->pm1_.state, 20.0f);
  EXPECT_FLOAT_EQ(this->pm25_.state, 31.0f);
  EXPECT_FLOAT_EQ(this->pm10_.state, 42.0f);
  this->set_values_(7, 9, 11);
  this->pm_.update();
  EXPECT_FLOAT_EQ(this->pm1_.state, 7.0f);
  EXPECT_FLOAT_EQ(this->pm25_.state, 9.0f);
  EXPECT_FLOAT_EQ(this->pm10_.state, 11.0f);
}

TEST_F(PM2005UpdateTest, MalfunctionIsNotPublishedAndRecovers) {
  this->bus_.status = MALFUNCTION;
  this->set_values_(5, 8, 12);
  this->pm_.update();
  this->pm_.update();
  EXPECT_FALSE(this->pm1_.has_state());
  EXPECT_TRUE(this->pm_.status_has_warning());

  this->bus_.status = DETECTING_COMPLETED;
  this->pm_.update();
  EXPECT_FLOAT_EQ(this->pm25_.state, 8.0f);
  EXPECT_FALSE(this->pm_.status_has_warning());
}

}  // namespace esphome::pm2005::testing
