#pragma once

#include <gtest/gtest.h>

#include <array>
#include <cstdint>

#include "esphome/components/i2c/i2c_bus.h"
#include "esphome/components/ina260/ina260.h"
#include "esphome/components/sensor/sensor.h"

namespace esphome::ina260::testing {

static constexpr uint8_t ADDRESS = 0x40;

// The chip's 16-bit registers, sent most significant byte first.
class RegisterBus final : public i2c::I2CBus {
 public:
  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    EXPECT_EQ(address, ADDRESS);
    const uint8_t reg = data[0];
    if (size == 3)
      this->registers[reg] = (data[1] << 8) | data[2];
    if (out_size > 0) {
      EXPECT_EQ(out_size, 2u);
      out[0] = this->registers[reg] >> 8;
      out[1] = this->registers[reg];
    }
    return i2c::ERROR_OK;
  }

  std::array<uint16_t, 256> registers{};
};

struct Fixture {
  RegisterBus bus;
  sensor::Sensor bus_voltage;
  sensor::Sensor current;
  sensor::Sensor power;
  INA260Component chip;

  Fixture() {
    this->chip.set_i2c_bus(&this->bus);
    this->chip.set_i2c_address(ADDRESS);
    this->chip.set_bus_voltage_sensor(&this->bus_voltage);
    this->chip.set_current_sensor(&this->current);
    this->chip.set_power_sensor(&this->power);
  }
};

}  // namespace esphome::ina260::testing
