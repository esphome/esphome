#pragma once

#include <gtest/gtest.h>

#include <array>
#include <cstdint>

#include "esphome/components/dps310/dps310.h"
#include "esphome/components/i2c/i2c_bus.h"
#include "esphome/components/sensor/sensor.h"

namespace esphome::dps310::testing {

static constexpr uint8_t ADDRESS = 0x77;

// The chip's register file; writes are accepted and dropped so the ready flags stay set.
class RegisterBus final : public i2c::I2CBus {
 public:
  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    EXPECT_EQ(address, ADDRESS);
    for (size_t i = 0; i < out_size; i++)
      out[i] = this->registers[(data[0] + i) & 0xFF];
    return i2c::ERROR_OK;
  }

  // c0 and c1 are 12-bit two's complement, packed into COEF 0x10-0x12 (datasheet 8.11)
  void set_temperature_coefficients(int16_t c0, int16_t c1) {
    const uint16_t u0 = c0 & 0x0FFF;
    const uint16_t u1 = c1 & 0x0FFF;
    this->registers[0x10] = u0 >> 4;
    this->registers[0x11] = ((u0 & 0x0F) << 4) | (u1 >> 8);
    this->registers[0x12] = u1;
  }

  // 24-bit two's complement temperature result, TMP_B2..TMP_B0
  void set_raw_temperature(int32_t raw) {
    this->registers[0x03] = raw >> 16;
    this->registers[0x04] = raw >> 8;
    this->registers[0x05] = raw;
  }

  std::array<uint8_t, 256> registers{};
};

struct Fixture {
  RegisterBus bus;
  sensor::Sensor temperature;
  DPS310Component chip{};

  Fixture() {
    this->chip.set_i2c_bus(&this->bus);
    this->chip.set_i2c_address(ADDRESS);
    this->chip.set_temperature_sensor(&this->temperature);
    // SENSOR_RDY, COEF_RDY, TMP_RDY and PRS_RDY
    this->bus.registers[0x08] = 0xF0;
  }

  float measure(int16_t c0, int16_t c1, int32_t raw) {
    this->bus.set_temperature_coefficients(c0, c1);
    this->bus.set_raw_temperature(raw);
    this->chip.setup();
    this->chip.update();
    return this->temperature.state;
  }
};

}  // namespace esphome::dps310::testing
