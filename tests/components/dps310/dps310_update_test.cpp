#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <cstdint>

#include "esphome/components/dps310/dps310.h"
#include "esphome/components/i2c/i2c_bus.h"
#include "esphome/components/sensor/sensor.h"

namespace esphome::dps310::testing {

static constexpr uint8_t DPS310_ADDRESS = 0x77;

// The chip's register file, with a switch to make every transfer fail.
// Writes are accepted and dropped, so the ready flags in MEAS_CFG stay set.
class FlakyBus final : public i2c::I2CBus {
 public:
  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    EXPECT_EQ(address, DPS310_ADDRESS);
    if (this->fail)
      return i2c::ERROR_NOT_ACKNOWLEDGED;
    for (size_t i = 0; i < out_size; i++)
      out[i] = this->registers[(data[0] + i) & 0xFF];
    return i2c::ERROR_OK;
  }

  std::array<uint8_t, 256> registers{};
  bool fail{false};
};

struct UpdateFixture {
  FlakyBus bus;
  sensor::Sensor temperature;
  DPS310Component chip{};

  UpdateFixture() {
    this->chip.set_i2c_bus(&this->bus);
    this->chip.set_i2c_address(DPS310_ADDRESS);
    this->chip.set_temperature_sensor(&this->temperature);
    // SENSOR_RDY, COEF_RDY, TMP_RDY and PRS_RDY
    this->bus.registers[0x08] = 0xF0;
    // c0 = 200, so a raw temperature of 0 reads 100 °C
    this->bus.registers[0x10] = 200 >> 4;
    this->bus.registers[0x11] = (200 & 0x0F) << 4;
    this->chip.setup();
  }
};

TEST(DPS310UpdateTest, ReadsAgainAfterAFailedStatusRead) {
  UpdateFixture f;
  ASSERT_FALSE(f.chip.is_failed());

  f.bus.fail = true;
  f.chip.update();
  EXPECT_TRUE(f.chip.status_has_warning());
  EXPECT_TRUE(std::isnan(f.temperature.state));

  // One failed MEAS_CFG read must not stop all later updates
  f.bus.fail = false;
  f.chip.update();
  EXPECT_FLOAT_EQ(f.temperature.state, 100.0f);
  EXPECT_FALSE(f.chip.status_has_warning());
}

}  // namespace esphome::dps310::testing
