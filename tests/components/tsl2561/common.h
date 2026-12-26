#pragma once

#include <gtest/gtest.h>

#include <array>
#include <cstdint>

#include "esphome/components/i2c/i2c_bus.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/tsl2561/tsl2561.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"

namespace esphome::tsl2561::testing {

static constexpr uint8_t ADDRESS = 0x39;
static constexpr uint8_t COMMAND_BIT = 0x80;

// The sensor's register file; the command byte carries the register in its low nibble.
class RegisterBus final : public i2c::I2CBus {
 public:
  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    EXPECT_EQ(address, ADDRESS);
    EXPECT_EQ(data[0] & COMMAND_BIT, COMMAND_BIT);
    const uint8_t reg = data[0] & 0x0F;
    if (size == 2)
      this->registers[reg] = data[1];
    for (size_t i = 0; i < out_size; i++)
      out[i] = this->registers[(reg + i) & 0x0F];
    return i2c::ERROR_OK;
  }

  // Channel counts as the ADC returns them, low byte first
  void set_channels(uint16_t ch0, uint16_t ch1) {
    this->registers[0x0C] = ch0;
    this->registers[0x0D] = ch0 >> 8;
    this->registers[0x0E] = ch1;
    this->registers[0x0F] = ch1 >> 8;
  }

  std::array<uint8_t, 16> registers{};
};

struct Fixture {
  RegisterBus bus;
  sensor::Sensor *illuminance;
  TSL2561Sensor chip;

  Fixture() : illuminance(&this->chip) {
    this->chip.set_i2c_bus(&this->bus);
    this->chip.set_i2c_address(ADDRESS);
    // 402 ms and 16x gain need no scaling, so the counts go into the datasheet formulas as they are
    this->chip.set_integration_time(TSL2561_INTEGRATION_402MS);
    this->chip.set_gain(TSL2561_GAIN_16X);
  }

  float measure(uint16_t ch0, uint16_t ch1) {
    this->bus.set_channels(ch0, ch1);
    this->chip.update();
    delay(422);
    App.scheduler.call(millis());
    return this->chip.state;
  }
};

}  // namespace esphome::tsl2561::testing
