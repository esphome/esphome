#pragma once

#include <array>
#include <cstdint>

#include "esphome/components/i2c/i2c_bus.h"

namespace esphome::mmc5983::testing {

static constexpr uint8_t ADDRESS = 0x30;
static constexpr uint8_t INTERNAL_CONTROL_0 = 0x09;
static constexpr uint8_t IC0_SET = 0x08;
static constexpr uint8_t IC0_RESET = 0x10;
static constexpr int32_t NULL_FIELD_OUTPUT = 131072;

// A chip in continuous mode whose output follows the sensing polarity left by the last SET or
// RESET: Output = +H + Offset after a SET, -H + Offset after a RESET (offset 0 here).
class PolarityBus final : public i2c::I2CBus {
 public:
  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    if (address != ADDRESS)
      return i2c::ERROR_NOT_ACKNOWLEDGED;
    if (size != 0) {
      this->pointer_ = data[0];
      if (size > 1 && this->pointer_ == INTERNAL_CONTROL_0) {
        if ((data[1] & IC0_SET) != 0)
          this->set_polarity = true;
        if ((data[1] & IC0_RESET) != 0)
          this->set_polarity = false;
      }
    }
    this->load_outputs_();
    for (size_t i = 0; i < out_size; i++)
      out[i] = this->registers_[this->pointer_++];
    return i2c::ERROR_OK;
  }

  // External field in counts (16384 counts per gauss) along the axes marked for the SET polarity
  std::array<int32_t, 3> field{};
  bool set_polarity{true};

 protected:
  // Registers 00H..06H: Xout0, Xout1, Yout0, Yout1, Zout0, Zout1, XYZout2
  void load_outputs_() {
    this->registers_[6] = 0;
    for (size_t i = 0; i < 3; i++) {
      const auto out =
          static_cast<uint32_t>(NULL_FIELD_OUTPUT + (this->set_polarity ? this->field[i] : -this->field[i]));
      this->registers_[2 * i] = out >> 10;
      this->registers_[2 * i + 1] = out >> 2;
      this->registers_[6] |= (out & 0x03) << (6 - 2 * i);
    }
  }

  std::array<uint8_t, 256> registers_{};
  uint8_t pointer_{0};
};

}  // namespace esphome::mmc5983::testing
