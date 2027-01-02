#include <gtest/gtest.h>

#include <array>
#include <utility>

#include "esphome/components/bme680/bme680.h"

namespace esphome::bme680::testing {

static constexpr uint8_t ADDRESS = 0x77;
static constexpr uint8_t RES_HEAT_0 = 0x5A;

// The chip's 256 registers behind an address pointer that moves on after every byte.
class RegisterBus final : public i2c::I2CBus {
 public:
  std::array<uint8_t, 256> registers{};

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

 protected:
  uint8_t pointer_{0};
};

// Heater calibration from a real BME680 (pimoroni/bme680-python issue #11):
// par_g1 = -30, par_g2 = -24754, par_g3 = 18, res_heat_range = 1, res_heat_val = 48.
static void load_calibration(RegisterBus &bus) {
  bus.registers[0xD0] = 0x61;  // chip id
  bus.registers[0x00] = 48;    // res_heat_val
  bus.registers[0x02] = 0x10;  // res_heat_range in bits 5:4
  bus.registers[0xEB] = 0x4E;  // par_g2 LSB
  bus.registers[0xEC] = 0x9F;  // par_g2 MSB
  bus.registers[0xED] = 0xE2;  // par_g1
  bus.registers[0xEE] = 0x12;  // par_g3
  bus.registers[0xEF] = 0x00;  // not calibration data
  bus.registers[0xF0] = 0x00;  // variant_id of a BME680
}

// res_heat_0 codes from Bosch's integer formula with the calibration above and 25 °C ambient.
TEST(BME680HeaterTest, HeaterCodeUsesTheGasCalibrationRegisters) {
  for (const auto &[temperature, code] : {std::pair<uint16_t, uint8_t>{200, 78}, {320, 106}, {400, 124}}) {
    RegisterBus bus;
    load_calibration(bus);
    BME680Component chip;
    chip.set_i2c_bus(&bus);
    chip.set_i2c_address(ADDRESS);
    chip.set_heater(temperature, 150);

    chip.setup();

    EXPECT_FALSE(chip.is_failed());
    EXPECT_EQ(static_cast<int>(bus.registers[RES_HEAT_0]), code) << "heater temperature " << temperature;
  }
}

}  // namespace esphome::bme680::testing
