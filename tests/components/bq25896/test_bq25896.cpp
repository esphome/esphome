#include <gtest/gtest.h>

#include <array>
#include <cmath>

#include "esphome/components/bq25896/bq25896.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"

namespace esphome::bq25896::testing {

static constexpr uint8_t ADDRESS = 0x6B;
static constexpr uint8_t REG_ADC_CONTROL = 0x02;
static constexpr uint8_t REG_CHARGE_CONTROL = 0x03;
static constexpr uint8_t REG_FAULT = 0x0C;
static constexpr uint8_t WD_RST = 0x40;
static constexpr uint8_t CONV_START = 0x80;
static constexpr uint8_t WATCHDOG_FAULT = 0x80;

// The full configuration of test.esp32-idf.yaml, as tests/component_tests/bq25896/test_init.py checks it is packed
static constexpr BQ25896RegisterWrite WRITES[] = {
    {0x07, 0x30, 0x30}, {0x00, 0x7F, 0x3A}, {0x04, 0x7F, 0x10},
    {0x05, 0xFF, 0x01}, {0x06, 0xFC, 0x5C}, {0x03, 0x1E, 0x16},
};

// The chip's registers behind an address pointer that moves on after every byte; writes to one register can fail
class RegisterBus final : public i2c::I2CBus {
 public:
  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    EXPECT_EQ(address, ADDRESS);
    if (size > 1 && data[0] == this->fail_write_register)
      return i2c::ERROR_NOT_ACKNOWLEDGED;
    if (out_size != 0 && size != 0 && data[0] == this->fail_read_register)
      return i2c::ERROR_NOT_ACKNOWLEDGED;
    if (size != 0) {
      this->pointer_ = data[0];
      for (size_t i = 1; i < size; i++)
        this->registers[this->pointer_++] = data[i];
    }
    for (size_t i = 0; i < out_size; i++) {
      const uint8_t reg = this->pointer_++;
      out[i] = this->registers[reg];
      // REG0C keeps a fault until it is read
      if (reg == 0x0C)
        this->registers[reg] = 0;
    }
    return i2c::ERROR_OK;
  }

  std::array<uint8_t, 0x100> registers{};
  int fail_write_register{-1};
  int fail_read_register{-1};

 protected:
  uint8_t pointer_{0};
};

class BQ25896Test : public ::testing::Test {
 protected:
  void SetUp() override {
    this->hub_.set_i2c_bus(&this->bus_);
    this->hub_.set_i2c_address(ADDRESS);
  }
  void TearDown() override { App.scheduler.cancel_timeout(&this->hub_, uint32_t{0}); }

  uint8_t &reg_(uint8_t address) { return this->bus_.registers[address]; }

  /// Values the configuration leaves alone, which every write must keep
  void fill_unowned_bits_() {
    this->reg_(0x00) = 0x80;  // EN_HIZ
    this->reg_(0x03) = 0xA1;  // BAT_LOADEN, OTG_CONFIG, MIN_VBAT_SEL
    this->reg_(0x04) = 0x80;  // EN_PUMPX
    this->reg_(0x06) = 0x03;  // BATLOWV, VRECHG
    this->reg_(0x07) = 0x8D;  // EN_TERM, EN_TIMER, CHG_TIMER, JEITA_ISET
  }

  void expect_configured_() {
    EXPECT_EQ(this->reg_(0x00), 0xBA);
    EXPECT_EQ(this->reg_(0x03) & ~WD_RST, 0xB7);
    EXPECT_EQ(this->reg_(0x04), 0x90);
    EXPECT_EQ(this->reg_(0x05), 0x01);
    EXPECT_EQ(this->reg_(0x06), 0x5F);
    EXPECT_EQ(this->reg_(0x07), 0xBD);
  }

  RegisterBus bus_;
  BQ25896Component hub_{WRITES, std::size(WRITES), true};
};

TEST_F(BQ25896Test, SetupWritesOnlyTheConfiguredBits) {
  this->fill_unowned_bits_();
  this->hub_.setup();
  EXPECT_FALSE(this->hub_.is_failed());
  this->expect_configured_();
}

TEST_F(BQ25896Test, WrongPartNumberFailsSetup) {
  this->reg_(0x14) = 0x08;  // PN 001
  this->hub_.setup();
  EXPECT_TRUE(this->hub_.is_failed());
  EXPECT_EQ(this->reg_(0x07), 0x00);
}

TEST_F(BQ25896Test, PollFeedsTheWatchdog) {
  this->hub_.setup();
  this->reg_(REG_CHARGE_CONTROL) &= ~WD_RST;
  this->hub_.update();
  EXPECT_EQ(this->reg_(REG_CHARGE_CONTROL) & WD_RST, WD_RST);
}

TEST_F(BQ25896Test, WatchdogFaultRestoresTheConfiguration) {
  this->hub_.setup();
  // The chip in default mode: reset values, watchdog fault set
  this->reg_(0x04) = 0x20;
  this->reg_(0x07) = 0x9D;
  this->reg_(REG_FAULT) = WATCHDOG_FAULT;
  this->fill_unowned_bits_();
  this->hub_.update();
  this->expect_configured_();
}

TEST_F(BQ25896Test, FailedWriteIsRetriedByTheNextPoll) {
  this->fill_unowned_bits_();
  this->reg_(0x03) |= 0x10;  // CHG_CONFIG at its power-on value
  this->bus_.fail_write_register = 0x06;
  this->hub_.setup();
  EXPECT_TRUE(this->hub_.status_has_warning());
  EXPECT_EQ(this->reg_(0x03), 0xA1);  // charging stays off until every limit is written
  this->bus_.fail_write_register = -1;
  this->hub_.update();
  EXPECT_FALSE(this->hub_.status_has_warning());
  this->expect_configured_();
}

TEST_F(BQ25896Test, FailedAdcReadKeepsTheWatchdogFault) {
  sensor::Sensor battery;
  this->hub_.set_battery_voltage_sensor(&battery);
  this->hub_.setup();
  this->reg_(0x07) = 0x00;
  this->reg_(REG_FAULT) = WATCHDOG_FAULT;
  this->bus_.fail_read_register = 0x0E;
  this->hub_.update();
  App.scheduler.call(millis());
  delay(1010);  // NOLINT: waits for the real one second conversion timer
  App.scheduler.call(millis());
  // The poll stopped before REG0C was read, so the fault is still there for the next one
  EXPECT_EQ(this->reg_(REG_FAULT), WATCHDOG_FAULT);
  EXPECT_EQ(this->reg_(0x07), 0x00);
}

TEST_F(BQ25896Test, AdcResultsArePublishedAfterOneShotConversion) {
  sensor::Sensor battery, system, bus, current;
  this->hub_.set_battery_voltage_sensor(&battery);
  this->hub_.set_system_voltage_sensor(&system);
  this->hub_.set_bus_voltage_sensor(&bus);
  this->hub_.set_charge_current_sensor(&current);
  this->hub_.setup();
  this->reg_(0x0E) = 0x5A;         // 2.304 + 90 * 0.02 V
  this->reg_(0x0F) = 0x5F;         // 2.304 + 95 * 0.02 V
  this->reg_(0x11) = 0x80 | 0x18;  // VBUS_GD, 2.6 + 24 * 0.1 V
  this->reg_(0x12) = 0x14;         // 20 * 50 mA
  this->hub_.update();
  EXPECT_EQ(this->reg_(REG_ADC_CONTROL) & (CONV_START | 0x40), CONV_START);
  EXPECT_TRUE(std::isnan(battery.state));
  App.scheduler.call(millis());
  delay(1010);  // NOLINT: waits for the real one second conversion timer
  App.scheduler.call(millis());
  EXPECT_FLOAT_EQ(battery.state, 4.104f);
  EXPECT_FLOAT_EQ(system.state, 4.204f);
  EXPECT_FLOAT_EQ(bus.state, 5.0f);
  EXPECT_FLOAT_EQ(current.state, 1.0f);
  // Without VBUS_GD the bus reads 0 V, not the 2.6 V offset
  this->reg_(0x11) = 0x00;
  this->hub_.update();
  App.scheduler.call(millis());
  delay(1010);  // NOLINT
  App.scheduler.call(millis());
  EXPECT_FLOAT_EQ(bus.state, 0.0f);
}

TEST(BQ25896Status, StringIndexes) {
  // CHRG_STAT in REG0B[4:3]
  EXPECT_EQ(charge_status_index(0x00), 0);
  EXPECT_EQ(charge_status_index(0x18), 3);
  // VBUS_STAT in REG0B[7:5]: 0 to 2 and 7 are named, the rest are unknown
  EXPECT_EQ(bus_status_index(0x00), BUS_STATUS_FIRST);
  EXPECT_EQ(bus_status_index(0x40), BUS_STATUS_FIRST + 2);
  EXPECT_EQ(bus_status_index(0xE0), BUS_STATUS_FIRST + 3);
  EXPECT_EQ(bus_status_index(0x60), STATUS_UNKNOWN);
}

}  // namespace esphome::bq25896::testing
