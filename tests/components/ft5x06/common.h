#pragma once

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <cstring>

#include "esphome/components/ft5x06/touchscreen/ft5x06_touchscreen.h"

namespace esphome::ft5x06::testing {

static constexpr uint8_t ADDRESS = 0x38;

// The chip's 8-bit registers; a read returns consecutive registers from the one addressed.
class RegisterBus final : public i2c::I2CBus {
 public:
  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    EXPECT_EQ(address, ADDRESS);
    if (out_size == 0)
      return i2c::ERROR_OK;
    EXPECT_EQ(size, 1u);
    EXPECT_LE(data[0] + out_size, this->registers.size());
    std::memcpy(out, &this->registers[data[0]], out_size);
    return i2c::ERROR_OK;
  }

  // One TOUCHn_XH..TOUCHn_YL group (D-FT5x06-1005 2.1.4 to 2.1.7), n counting from 0
  void set_touch(uint8_t n, uint8_t event, uint8_t id, uint16_t x, uint16_t y) {
    uint8_t *p = &this->registers[FT5X06_TOUCH_DATA + n * 6];
    p[0] = (event << 6) | (x >> 8);
    p[1] = x & 0xFF;
    p[2] = (id << 4) | (y >> 8);
    p[3] = y & 0xFF;
  }

  std::array<uint8_t, 256> registers{};
};

}  // namespace esphome::ft5x06::testing
