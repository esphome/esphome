#pragma once

#include <gtest/gtest.h>

#include <array>
#include <cstdint>

#include "esphome/components/i2c/i2c_bus.h"
#include "esphome/components/ina219/ina219.h"
#include "esphome/components/sensor/sensor.h"

namespace esphome::ina219::testing {

static constexpr uint8_t ADDRESS = 0x40;
static constexpr uint8_t REGISTER_CALIBRATION = 0x05;

// The chip's 16-bit registers, most significant byte first.
class RegisterBus final : public i2c::I2CBus {
 public:
  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    EXPECT_EQ(address, ADDRESS);
    if (out_size == 0) {
      EXPECT_EQ(size, 3u);
      this->registers[data[0]] = (data[1] << 8) | data[2];
      return i2c::ERROR_OK;
    }
    EXPECT_EQ(size, 1u);
    EXPECT_EQ(out_size, 2u);
    out[0] = this->registers[data[0]] >> 8;
    out[1] = this->registers[data[0]];
    return i2c::ERROR_OK;
  }

  std::array<uint16_t, 256> registers{};
};

// Default config (0.1 ohm, 3.2 A): 98 uA current LSB, so the power LSB is 1.96 mW
struct Fixture {
  RegisterBus bus;
  sensor::Sensor current;
  sensor::Sensor power;
  INA219Component chip;

  Fixture() {
    this->chip.set_i2c_bus(&this->bus);
    this->chip.set_i2c_address(ADDRESS);
    this->chip.set_shunt_resistance_ohm(0.1f);
    this->chip.set_max_current_a(3.2f);
    this->chip.set_max_voltage_v(32.0f);
    this->chip.set_current_sensor(&this->current);
    this->chip.set_power_sensor(&this->power);
    this->chip.setup();
    // 0.04096 / (98 uA * 0.1 ohm), SBOS448G Equation 1
    EXPECT_EQ(this->bus.registers[REGISTER_CALIBRATION], 4179);
  }
};

}  // namespace esphome::ina219::testing
