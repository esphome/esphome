#include <gtest/gtest.h>

#include <cmath>

#include "esphome/components/ads1115/ads1115.h"
#include "esphome/components/ads1xxx/ads1xxx.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"

namespace esphome::ads1115::testing {
namespace {

constexpr uint8_t ADDRESS = 0x48;
constexpr uint8_t REGISTER_CONVERSION = 0x00;
constexpr uint8_t REGISTER_CONFIG = 0x01;
// Data rate codes of the ADS1115 in samples per second
constexpr uint16_t DATA_RATES[] = {8, 16, 32, 64, 128, 250, 475, 860};
constexpr uint16_t RATE_8 = 0;
constexpr uint16_t RATE_860 = 7;
constexpr uint16_t MUX_A0_GND = 0b100;
constexpr uint16_t MUX_A1_GND = 0b101;
constexpr uint16_t GAIN_2_048 = 0b010;

// Same formula as sensor/__init__.py: one conversion at a data rate 10 % slow
uint8_t conversion_delay_ms(uint16_t rate) {
  return static_cast<uint8_t>(std::ceil(1000.0 / (0.9 * DATA_RATES[rate])));
}

uint16_t config_bits(uint16_t mux, uint16_t rate) { return (mux << 12) | (GAIN_2_048 << 9) | (rate << 5); }

int16_t raw_for_mux(uint16_t mux) { return static_cast<int16_t>(0x1000 * (mux - 3)); }

// Continuous mode at the worst case of the datasheet: a config write lands just as a conversion with the old
// settings starts, that conversion completes first (SBAS444E 7.4.2.2), and every conversion runs 10 % slow.
// Until the first conversion with the new settings ends, the conversion register holds the old input.
class FakeBus final : public i2c::I2CBus {
 public:
  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    EXPECT_EQ(address, ADDRESS);
    if (size == 3 && data[0] == REGISTER_CONFIG) {
      const uint16_t config = encode_uint16(data[1], data[2]);
      const uint32_t now = micros();
      this->old_mux_ = this->ready_(now) ? this->mux_ : this->old_mux_;
      this->ready_at_ = now + period_us(this->config_) + period_us(config);
      this->config_ = config;
      this->mux_ = (config >> 12) & 0b111;
      return i2c::ERROR_OK;
    }
    if (size == 1 && data[0] == REGISTER_CONVERSION && out_size == 2) {
      const auto raw = static_cast<uint16_t>(raw_for_mux(this->ready_(micros()) ? this->mux_ : this->old_mux_));
      out[0] = raw >> 8;
      out[1] = raw & 0xFF;
      return i2c::ERROR_OK;
    }
    ADD_FAILURE() << "unexpected transfer";
    return i2c::ERROR_UNKNOWN;
  }

 protected:
  static uint32_t period_us(uint16_t config) {
    return static_cast<uint32_t>(std::ceil(1e6 / (0.9 * DATA_RATES[(config >> 5) & 0b111])));
  }
  bool ready_(uint32_t now) const { return static_cast<int32_t>(now - this->ready_at_) >= 0; }

  uint16_t config_{0};
  uint16_t mux_{0};
  uint16_t old_mux_{0};
  uint32_t ready_at_{0};
};

class ADS1115ContinuousTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->ads_.set_i2c_bus(&this->bus_);
    this->ads_.set_i2c_address(ADDRESS);
    this->ads_.setup();
  }

  // Returns true when the reading belongs to the requested input
  bool reads_own_input_(uint16_t mux, uint16_t rate) {
    const uint16_t bits = config_bits(mux, rate);
    const float volts = this->ads_.request_measurement(bits, conversion_delay_ms(rate));
    return volts == ads1xxx::to_volts(raw_for_mux(mux), bits);
  }

  FakeBus bus_;
  ADS1115Component ads_{true};
};

}  // namespace

TEST_F(ADS1115ContinuousTest, SwitchingInputsAt860SpsReadsTheNewInput) {
  EXPECT_TRUE(this->reads_own_input_(MUX_A0_GND, RATE_860));
  EXPECT_TRUE(this->reads_own_input_(MUX_A1_GND, RATE_860));
  EXPECT_TRUE(this->reads_own_input_(MUX_A0_GND, RATE_860));
}

TEST_F(ADS1115ContinuousTest, SwitchingInputsAt8SpsReadsTheNewInput) {
  EXPECT_TRUE(this->reads_own_input_(MUX_A0_GND, RATE_8));
  EXPECT_TRUE(this->reads_own_input_(MUX_A1_GND, RATE_8));
}

TEST_F(ADS1115ContinuousTest, FastInputAfterSlowInputWaitsForTheSlowConversion) {
  EXPECT_TRUE(this->reads_own_input_(MUX_A0_GND, RATE_8));
  EXPECT_TRUE(this->reads_own_input_(MUX_A1_GND, RATE_860));
}

}  // namespace esphome::ads1115::testing
