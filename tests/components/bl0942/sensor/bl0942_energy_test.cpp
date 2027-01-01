#include <gtest/gtest.h>

#include <cstdint>

#include "esphome/components/bl0942/bl0942.h"
#include "esphome/components/sensor/sensor.h"
#include "../common.h"

namespace esphome::bl0942::testing {

namespace {

constexpr uint8_t FORWARD = 0x00;
constexpr uint8_t REVERSE = 0x01;

class BL0942EnergyTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->sut_.set_uart_parent(&this->uart_);
    this->sut_.set_energy_reference(2.0f);  // two pulses are 1 kWh
    this->sut_.set_energy_sensor(&this->energy_);
    this->sut_.set_import_active_energy_sensor(&this->import_);
    this->sut_.set_export_active_energy_sensor(&this->export_);
  }

  void receive_(uint32_t cf_cnt, uint8_t status) {
    const Bytes bytes = packet(0, cf_cnt, status);
    this->uart_.rx.insert(this->uart_.rx.end(), bytes.begin(), bytes.end());
    this->sut_.loop();
  }

  FakeUART uart_;
  BL0942 sut_;
  sensor::Sensor energy_;
  sensor::Sensor import_;
  sensor::Sensor export_;
};

// The chip may still hold a count from before the boot, from either direction: `reset` can be off,
// or the reset command can get lost.
TEST_F(BL0942EnergyTest, FirstPacketIsTheStartingPoint) {
  this->sut_.set_reset(true);
  this->sut_.setup();
  this->receive_(1000, REVERSE);
  EXPECT_FLOAT_EQ(this->import_.state, 0.0f);
  EXPECT_FLOAT_EQ(this->export_.state, 0.0f);
  EXPECT_FLOAT_EQ(this->energy_.state, 500.0f);
}

TEST_F(BL0942EnergyTest, PulsesGoToTheirDirection) {
  this->receive_(0, FORWARD);
  this->receive_(10, FORWARD);
  this->receive_(14, REVERSE);
  this->receive_(16, FORWARD);
  EXPECT_FLOAT_EQ(this->import_.state, 6.0f);
  EXPECT_FLOAT_EQ(this->export_.state, 2.0f);
  EXPECT_FLOAT_EQ(this->energy_.state, 8.0f);
}

// The other bits of the status byte say nothing about the direction.
TEST_F(BL0942EnergyTest, OtherStatusBitsAreIgnored) {
  this->receive_(0, FORWARD);
  this->receive_(4, (uint8_t) ~REVERSE);
  this->receive_(10, 0xFF);
  EXPECT_FLOAT_EQ(this->import_.state, 2.0f);
  EXPECT_FLOAT_EQ(this->export_.state, 3.0f);
}

TEST_F(BL0942EnergyTest, NothingIsCountedWithoutPulses) {
  this->receive_(6, FORWARD);
  this->receive_(6, REVERSE);
  EXPECT_FLOAT_EQ(this->import_.state, 0.0f);
  EXPECT_FLOAT_EQ(this->export_.state, 0.0f);
}

// A counter which drops started again from zero, so only the new pulses are added.
TEST_F(BL0942EnergyTest, ChipResetKeepsBothTotals) {
  this->receive_(0, FORWARD);
  this->receive_(100, FORWARD);
  this->receive_(150, REVERSE);
  this->receive_(2, REVERSE);
  EXPECT_FLOAT_EQ(this->import_.state, 50.0f);
  EXPECT_FLOAT_EQ(this->export_.state, 26.0f);
}

}  // namespace

}  // namespace esphome::bl0942::testing
