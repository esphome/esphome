#pragma once

#include <array>
#include <cstdint>

#include "esphome/components/i2c/i2c_bus.h"

namespace esphome::apds9306::testing {

static constexpr uint8_t ADDRESS = 0x52;
static constexpr uint8_t MAIN_STATUS = 0x07;
static constexpr uint8_t ALS_DATA_0 = 0x0D;
static constexpr uint8_t ALS_DATA_STATUS = 0x08;

// The chip's registers behind an address pointer that moves on after every byte.
class RegisterBus final : public i2c::I2CBus {
 public:
  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    if (address != ADDRESS)
      return i2c::ERROR_NOT_ACKNOWLEDGED;
    if (size != 0) {
      this->pointer_ = data[0];
      for (size_t i = 1; i < size; i++)
        this->registers[this->pointer_++] = data[i];
    }
    for (size_t i = 0; i < out_size; i++)
      out[i] = this->registers[this->pointer_++];
    return i2c::ERROR_OK;
  }

  // Puts a 20 bit ALS count in ALS_DATA and flags it as new in MAIN_STATUS.
  void set_als_counts(uint32_t counts) {
    this->registers[MAIN_STATUS] = ALS_DATA_STATUS;
    this->registers[ALS_DATA_0] = counts & 0xFF;
    this->registers[ALS_DATA_0 + 1] = (counts >> 8) & 0xFF;
    this->registers[ALS_DATA_0 + 2] = (counts >> 16) & 0x0F;
  }

  std::array<uint8_t, 256> registers{};

 protected:
  uint8_t pointer_{0};
};

}  // namespace esphome::apds9306::testing
