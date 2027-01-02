#pragma once

#include <gtest/gtest.h>

#include <cstring>

#include "esphome/components/ektf2232/touchscreen/ektf2232.h"

namespace esphome::ektf2232::testing {

static constexpr uint8_t ADDRESS = 0x15;

// Returns one 8-byte touch report. When `fail` is set the read NACKs after leaving junk in the
// buffer, as a bus error part way through a transfer can.
class FakeBus final : public i2c::I2CBus {
 public:
  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    EXPECT_EQ(address, ADDRESS);
    if (out_size == 0)
      return i2c::ERROR_OK;
    EXPECT_EQ(out_size, sizeof(this->report));
    if (this->fail) {
      memset(out, 0xFF, out_size);
      return i2c::ERROR_NOT_ACKNOWLEDGED;
    }
    memcpy(out, this->report, out_size);
    return i2c::ERROR_OK;
  }

  bool fail{false};
  // Header, then X/Y of two touches packed as 12 bits each, then the finger bitmap
  uint8_t report[8]{0x5A, 0x12, 0x34, 0x56, 0x00, 0x00, 0x00, 0x01};
};

}  // namespace esphome::ektf2232::testing
