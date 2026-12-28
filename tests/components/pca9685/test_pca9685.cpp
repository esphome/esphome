#include <gtest/gtest.h>

#include <array>

#include "esphome/components/pca9685/pca9685_output.h"

namespace esphome::pca9685::testing {

static constexpr uint8_t ADDRESS = 0x40;
static constexpr uint8_t PRE_SCALE_REG = 0xFE;

// The chip's registers behind an address pointer that moves on after every byte.
class RegisterBus final : public i2c::I2CBus {
 public:
  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    EXPECT_EQ(address, ADDRESS);
    if (size != 0) {
      this->pointer_ = data[0];
      for (size_t i = 1; i < size; i++)
        this->registers[this->pointer_++] = data[i];
    }
    for (size_t i = 0; i < out_size; i++)
      out[i] = this->registers[this->pointer_++];
    return i2c::ERROR_OK;
  }

  std::array<uint8_t, 256> registers{};

 protected:
  uint8_t pointer_{0};
};

static int prescaler_for(float frequency) {
  RegisterBus bus;
  PCA9685Output output;
  output.set_i2c_bus(&bus);
  output.set_i2c_address(ADDRESS);
  output.set_frequency(frequency);
  output.setup();
  return bus.registers[PRE_SCALE_REG];
}

// Datasheet 7.3.5 equation 1: prescale value = round(25 MHz / (4096 * update_rate)) - 1.
TEST(PCA9685Prescaler, RoundsToTheNearestValue) {
  // Equation 2: 200 Hz gives 30 (0x1E), the chip's default.
  EXPECT_EQ(prescaler_for(200), 30);
  // 25 MHz / (4096 * 60 Hz) = 101.7, so 101 (59.8 Hz) and not 100 (60.4 Hz).
  EXPECT_EQ(prescaler_for(60), 101);
  // 25 MHz / (4096 * 50 Hz) = 122.07, so 121 either way.
  EXPECT_EQ(prescaler_for(50), 121);
}

TEST(PCA9685Prescaler, StaysInsideTheChipLimits) {
  EXPECT_EQ(prescaler_for(1525.88f), 3);
  EXPECT_EQ(prescaler_for(23.84f), 255);
}

}  // namespace esphome::pca9685::testing
