#include <gtest/gtest.h>

#include <cstring>

#include "esphome/components/ens210/ens210.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"

namespace esphome::ens210::testing {
namespace {

constexpr uint8_t ADDRESS = 0x43;
constexpr uint8_t SENS_RUN = 0x21;
constexpr uint8_t SENS_START = 0x22;
constexpr uint8_t T_VAL = 0x30;

// CRC-7 over the 17 bit payload (16 data bits and the valid bit), as the datasheet and the driver
// compute it: polynomial 0x89, initial vector 0x7F.
uint32_t crc7(uint32_t val) {
  uint32_t pol = 0x89UL << (17 - 7 - 1);
  uint32_t bit = 1UL << 16;
  val = (val << 7) | 0x7F;
  bit <<= 7;
  pol <<= 7;
  while (bit & (0x1FFFFUL << 7)) {
    if (bit & val)
      val ^= pol;
    bit >>= 1;
    pol >>= 1;
  }
  return val;
}

// Packs a valid reading into the three little endian bytes of T_VAL or H_VAL.
void pack(uint16_t value, uint8_t *out) {
  const uint32_t payload = (1UL << 16) | value;
  const uint32_t word = (crc7(payload) << 17) | payload;
  out[0] = word & 0xFF;
  out[1] = (word >> 8) & 0xFF;
  out[2] = (word >> 16) & 0xFF;
}

// 19082 / 64 K = 25.00625 C and 25600 / 512 = 50 %RH. When `fail_data` is set the read of
// T_VAL/H_VAL is not acknowledged.
constexpr uint16_t RAW_TEMPERATURE = 19082;
constexpr uint16_t RAW_HUMIDITY = 25600;

class FakeBus final : public i2c::I2CBus {
 public:
  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    EXPECT_EQ(address, ADDRESS);
    if (out_size == 0) {
      EXPECT_EQ(size, 2u);
      EXPECT_TRUE(data[0] == SENS_RUN || data[0] == SENS_START);
      return i2c::ERROR_OK;
    }
    EXPECT_EQ(size, 1u);
    EXPECT_EQ(data[0], T_VAL);
    EXPECT_EQ(out_size, 6u);
    if (this->fail_data)
      return i2c::ERROR_NOT_ACKNOWLEDGED;
    pack(RAW_TEMPERATURE, out);
    pack(RAW_HUMIDITY, out + 3);
    return i2c::ERROR_OK;
  }

  bool fail_data{false};
};

class ENS210WarningTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->ens_.set_i2c_bus(&this->bus_);
    this->ens_.set_i2c_address(ADDRESS);
    this->ens_.set_temperature_sensor(&this->temperature_);
    this->ens_.set_humidity_sensor(&this->humidity_);
  }

  // update() starts a single measurement and reads it from a 130 ms timeout; run the scheduler
  // until that timeout has fired.
  void run_update_() {
    this->ens_.update();
    for (int i = 0; i < 20; i++) {
      delay(10);  // NOLINT
      App.scheduler.call(millis());
    }
  }

  FakeBus bus_;
  ENS210Component ens_;
  sensor::Sensor temperature_;
  sensor::Sensor humidity_;
};

}  // namespace

TEST_F(ENS210WarningTest, ValuesArePublished) {
  this->run_update_();
  EXPECT_FLOAT_EQ(this->temperature_.state, RAW_TEMPERATURE / 64.0f - 273.15f);
  EXPECT_FLOAT_EQ(this->humidity_.state, 50.0f);
  EXPECT_FALSE(this->ens_.status_has_warning());
}

TEST_F(ENS210WarningTest, FailedReadSetsWarning) {
  this->bus_.fail_data = true;
  this->run_update_();
  EXPECT_FALSE(this->temperature_.has_state());
  EXPECT_TRUE(this->ens_.status_has_warning());
}

// One failed read must not leave the warning set once readings work again.
TEST_F(ENS210WarningTest, WarningClearsOnceReadsWorkAgain) {
  this->bus_.fail_data = true;
  this->run_update_();
  EXPECT_TRUE(this->ens_.status_has_warning());
  this->bus_.fail_data = false;
  this->run_update_();
  EXPECT_FLOAT_EQ(this->humidity_.state, 50.0f);
  EXPECT_FALSE(this->ens_.status_has_warning());
}

}  // namespace esphome::ens210::testing
