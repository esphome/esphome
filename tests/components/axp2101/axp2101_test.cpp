#include <gtest/gtest.h>

#include <array>
#include <cmath>

#include "esphome/components/axp2101/axp2101.h"

namespace esphome::axp2101::testing {

static constexpr uint8_t ADDRESS = 0x34;

// The chip's registers behind an address pointer that moves on after every byte
class RegisterBus final : public i2c::I2CBus {
 public:
  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    EXPECT_EQ(address, ADDRESS);
    if (size != 0 && data[0] == this->fail_register)
      return i2c::ERROR_NOT_ACKNOWLEDGED;
    if (size != 0) {
      this->pointer_ = data[0];
      for (size_t i = 1; i < size; i++) {
        this->writes++;
        this->registers[this->pointer_++] = data[i];
      }
    }
    for (size_t i = 0; i < out_size; i++)
      out[i] = this->registers[this->pointer_++];
    return i2c::ERROR_OK;
  }

  void set(uint8_t reg, std::initializer_list<uint8_t> values) {
    for (uint8_t value : values)
      this->registers[reg++] = value;
  }

  std::array<uint8_t, 256> registers{};
  int writes{0};
  /// Transfers that start at this register fail
  int fail_register{-1};

 protected:
  uint8_t pointer_{0};
};

static AXP2101StatusRegisters published_status;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

class AXP2101Test : public ::testing::Test {
 protected:
  void SetUp() override {
    // Read from a LilyGO T-Camera S3 that runs on USB without a battery
    this->bus_.set(0x00, {0x20, 0x15, 0x00, 0x4A});
    this->bus_.set(0x30, {0x22});
    this->bus_.set(0x34, {0x01, 0x75, 0x82, 0x58, 0x13, 0x77, 0x13, 0x75, 0x1B, 0x15});
    this->hub_.set_i2c_bus(&this->bus_);
    this->hub_.set_i2c_address(ADDRESS);
    this->hub_.set_battery_level_sensor(&this->level_);
    this->hub_.set_battery_voltage_sensor(&this->battery_);
    this->hub_.set_vbus_voltage_sensor(&this->vbus_);
    this->hub_.set_internal_temperature_sensor(&this->temperature_);
    this->hub_.set_status_publisher([](const AXP2101StatusRegisters &status) { published_status = status; });
    published_status = {};
  }

  RegisterBus bus_;
  AXP2101Component hub_;
  sensor::Sensor level_;
  sensor::Sensor battery_;
  sensor::Sensor vbus_;
  sensor::Sensor temperature_;
};

TEST_F(AXP2101Test, SetupOnlyAddsTheAdcChannelsOfTheSensors) {
  this->hub_.setup();
  EXPECT_FALSE(this->hub_.is_failed());
  EXPECT_EQ(this->bus_.registers[0x30], 0x22 | 0x15);
  EXPECT_EQ(this->bus_.writes, 1);
}

TEST_F(AXP2101Test, AnotherChipIsNotWritten) {
  this->bus_.registers[0x03] = 0x47;
  this->hub_.setup();
  EXPECT_TRUE(this->hub_.is_failed());
  EXPECT_EQ(this->bus_.writes, 0);
}

TEST_F(AXP2101Test, OnUsbWithoutBattery) {
  this->hub_.update();
  EXPECT_TRUE(std::isnan(this->level_.state));
  EXPECT_TRUE(std::isnan(this->battery_.state));
  EXPECT_NEAR(this->vbus_.state, 4.983f, 0.0005f);
  EXPECT_NEAR(this->temperature_.state, 39.05f, 0.005f);
  EXPECT_EQ(published_status, (AXP2101StatusRegisters{0x20, 0x15}));
}

TEST_F(AXP2101Test, OnBattery) {
  this->bus_.set(0x00, {0x08, 0x55});
  // The battery result has 13 bits; the reserved bits above it are ignored
  this->bus_.set(0x34, {0xEF, 0x3C});
  this->bus_.registers[0xA4] = 73;
  this->hub_.update();
  EXPECT_EQ(this->level_.state, 73.0f);
  EXPECT_NEAR(this->battery_.state, 3.900f, 0.0005f);
  EXPECT_TRUE(std::isnan(this->vbus_.state));
}

TEST_F(AXP2101Test, AChannelWithoutAResultIsUnknown) {
  this->bus_.set(0x00, {0x28});
  this->bus_.set(0x34, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0});
  this->hub_.update();
  EXPECT_TRUE(std::isnan(this->battery_.state));
  EXPECT_TRUE(std::isnan(this->vbus_.state));
  EXPECT_TRUE(std::isnan(this->temperature_.state));
}

TEST_F(AXP2101Test, FailedReadSetsTheWarningUntilTheNextGoodUpdate) {
  // Status, measurements and battery level
  for (int reg : {0x00, 0x34, 0xA4}) {
    this->bus_.fail_register = reg;
    this->hub_.update();
    EXPECT_TRUE(this->hub_.status_has_warning()) << reg;
    this->bus_.fail_register = -1;
    this->hub_.update();
    EXPECT_FALSE(this->hub_.status_has_warning()) << reg;
  }
}

TEST_F(AXP2101Test, SetupFailsWhenTheAdcCannotBeSwitchedOn) {
  this->bus_.fail_register = 0x30;
  this->hub_.setup();
  EXPECT_TRUE(this->hub_.is_failed());
}

}  // namespace esphome::axp2101::testing
