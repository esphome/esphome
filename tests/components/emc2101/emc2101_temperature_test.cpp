#include <gtest/gtest.h>

#include <array>
#include <cstdint>

#include "esphome/components/emc2101/emc2101.h"
#include "esphome/components/i2c/i2c_bus.h"

namespace esphome::emc2101::testing {

static constexpr uint8_t ADDRESS = 0x4C;
static constexpr uint8_t REG_INTERNAL_TEMP = 0x00;

// The chip's 8-bit register file
class RegisterBus final : public i2c::I2CBus {
 public:
  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    EXPECT_EQ(address, ADDRESS);
    for (size_t i = 0; i < out_size; i++)
      out[i] = this->registers[(data[0] + i) & 0xFF];
    return i2c::ERROR_OK;
  }

  std::array<uint8_t, 256> registers{};
};

struct InternalCase {
  uint8_t raw;
  float celsius;
};

class EMC2101InternalTemperatureTest : public ::testing::TestWithParam<InternalCase> {};

// EMC2101 datasheet Rev 2.54, 5.5.1, Table 5.3: the internal diode reads in 1 C steps as two's complement
TEST_P(EMC2101InternalTemperatureTest, IsTwosComplement) {
  RegisterBus bus;
  Emc2101Component chip;
  chip.set_i2c_bus(&bus);
  chip.set_i2c_address(ADDRESS);
  bus.registers[REG_INTERNAL_TEMP] = GetParam().raw;
  EXPECT_FLOAT_EQ(chip.get_internal_temperature(), GetParam().celsius);
}

INSTANTIATE_TEST_SUITE_P(Table5_3, EMC2101InternalTemperatureTest,
                         ::testing::Values(InternalCase{0xC0, -64.0f}, InternalCase{0xC9, -55.0f},
                                           InternalCase{0xFF, -1.0f}, InternalCase{0x00, 0.0f},
                                           InternalCase{0x19, 25.0f}, InternalCase{0x7F, 127.0f}));

}  // namespace esphome::emc2101::testing
