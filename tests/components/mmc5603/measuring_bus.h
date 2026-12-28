#pragma once

#include <array>
#include <cstdint>

#include "esphome/components/i2c/i2c_bus.h"
#include "esphome/core/hal.h"

namespace esphome::mmc5603::testing {

static constexpr uint8_t ADDRESS = 0x30;
static constexpr uint8_t STATUS1 = 0x18;
static constexpr uint8_t CONTROL0 = 0x1B;
static constexpr uint8_t MEAS_M_DONE = 0x40;
static constexpr uint8_t TAKE_MEAS_M = 0x01;
// tTM at BW=00
static constexpr uint32_t MEASUREMENT_TIME_MS = 7;

// A chip that, after Take_meas_M is written to Control 0, keeps the old output registers until the
// measurement time has passed, then loads the new result and sets Meas_m_done in Status1.
class MeasuringBus final : public i2c::I2CBus {
 public:
  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    if (address != ADDRESS)
      return i2c::ERROR_NOT_ACKNOWLEDGED;
    if (size != 0) {
      this->pointer_ = data[0];
      if (size > 1 && this->pointer_ == CONTROL0 && (data[1] & TAKE_MEAS_M) != 0) {
        this->measuring_ = true;
        this->measurements_started++;
        this->started_ = millis();
        this->registers[STATUS1] &= ~MEAS_M_DONE;
      }
    }
    if (this->measuring_ && this->completes && millis() - this->started_ >= MEASUREMENT_TIME_MS) {
      this->measuring_ = false;
      for (size_t i = 0; i < this->result.size(); i++)
        this->registers[i] = this->result[i];
      this->registers[STATUS1] |= MEAS_M_DONE;
    }
    for (size_t i = 0; i < out_size; i++)
      out[i] = this->registers[this->pointer_++];
    return i2c::ERROR_OK;
  }

  // Output registers 00H..08H: Xout0, Xout1, Yout0, Yout1, Zout0, Zout1, Xout2, Yout2, Zout2
  void set_result(uint32_t x, uint32_t y, uint32_t z) {
    const uint32_t axes[3] = {x, y, z};
    for (size_t i = 0; i < 3; i++) {
      this->result[2 * i] = axes[i] >> 12;
      this->result[2 * i + 1] = axes[i] >> 4;
    }
  }

  std::array<uint8_t, 256> registers{};
  std::array<uint8_t, 9> result{};
  bool completes{true};
  uint32_t measurements_started{0};

 protected:
  uint8_t pointer_{0};
  bool measuring_{false};
  uint32_t started_{0};
};

}  // namespace esphome::mmc5603::testing
