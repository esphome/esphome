#pragma once

#include <gtest/gtest.h>

#include <array>
#include <cstdint>

#include "esphome/components/i2c/i2c_bus.h"
#include "esphome/components/ina226/ina226.h"
#include "esphome/components/sensor/sensor.h"

namespace esphome::ina226::testing {

static constexpr uint8_t ADDRESS = 0x40;
// 1 mA current LSB, so the power LSB is 25 mW (SBOS547C 6.5.1, Table 6-1)
static constexpr uint32_t CURRENT_LSB_UA = 1000;
static constexpr uint16_t CALIBRATION = 0x0A00;

// The chip's 16-bit registers, read most significant byte first.
class RegisterBus final : public i2c::I2CBus {
 public:
  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    EXPECT_EQ(address, ADDRESS);
    EXPECT_EQ(out_size, 2u);
    out[0] = this->registers[data[0]] >> 8;
    out[1] = this->registers[data[0]];
    return i2c::ERROR_OK;
  }

  std::array<uint16_t, 256> registers{};
};

struct Fixture {
  RegisterBus bus;
  sensor::Sensor current;
  sensor::Sensor power;
  INA226Component chip{CURRENT_LSB_UA, CALIBRATION};

  Fixture() {
    this->chip.set_i2c_bus(&this->bus);
    this->chip.set_i2c_address(ADDRESS);
    this->chip.set_current_sensor(&this->current);
    this->chip.set_power_sensor(&this->power);
  }
};

}  // namespace esphome::ina226::testing
