#include <gtest/gtest.h>

#include <array>
#include <cstdint>

#include "esphome/components/ina2xx_base/ina2xx_base.h"

namespace esphome::ina2xx_base::testing {

static constexpr uint16_t DIAG_CHARGEOF = 1 << 10;
static constexpr uint16_t DIAG_ENERGYOF = 1 << 11;
static constexpr uint64_t ENERGY_ROLLOVER = uint64_t{1} << 40;
static constexpr uint64_t CHARGE_ROLLOVER = uint64_t{1} << 39;

// An INA228 whose registers hold fixed values, sent most significant byte first.
class FakeINA228 final : public INA2XX {
 public:
  FakeINA228() {
    this->registers[RegisterMap::REG_MANUFACTURER_ID] = 0x5449;
    this->registers[RegisterMap::REG_DEVICE_ID] = 0x2281;
    this->set_model(INAModel::INA_228);
    this->set_shunt_resistance_ohm(0.001f);
    // CURRENT_LSB = 10 A / 2^19
    this->set_max_current_a(10.0f);
  }

  bool diagnostics() { return this->read_diagnostics_and_act_(); }
  bool energy(double &joules, double &watt_hours) { return this->read_energy_(joules, watt_hours); }
  bool charge(double &coulombs, double &amp_hours) { return this->read_charge_(coulombs, amp_hours); }

  std::array<uint64_t, 64> registers{};

 protected:
  bool read_ina_register(uint8_t a_register, uint8_t *data, size_t len) override {
    for (size_t i = 0; i < len; i++)
      data[i] = this->registers[a_register] >> (8 * (len - 1 - i));
    return true;
  }
  bool write_ina_register(uint8_t a_register, const uint8_t *data, size_t len) override {
    uint64_t value = 0;
    for (size_t i = 0; i < len; i++)
      value = (value << 8) | data[i];
    this->registers[a_register] = value;
    return true;
  }
};

// SLYS021A 8.1.2, Equation 6: Energy [J] = 16 x 3.2 x CURRENT_LSB x ENERGY
TEST(INA2XXTest, EnergyWithoutOverflow) {
  FakeINA228 chip;
  chip.setup();
  chip.registers[RegisterMap::REG_ENERGY] = 1000;
  double joules = 0, watt_hours = 0;
  ASSERT_TRUE(chip.energy(joules, watt_hours));
  // 51.2 x 10 A / 2^19 = 0.9765625 mJ per count
  EXPECT_NEAR(joules, 0.9765625, 1e-6);
}

// SLYS021A 8.1.2: on overflow the 40-bit ENERGY register rolls over and starts from zero,
// so each overflow adds 2^40 counts, which have to be scaled like the register itself.
TEST(INA2XXTest, EnergyAfterOverflowIsInJoules) {
  FakeINA228 chip;
  chip.setup();
  chip.registers[RegisterMap::REG_DIAG_ALRT] = DIAG_ENERGYOF;
  ASSERT_TRUE(chip.diagnostics());
  chip.registers[RegisterMap::REG_ENERGY] = 1000;
  double joules = 0, watt_hours = 0;
  ASSERT_TRUE(chip.energy(joules, watt_hours));
  // 2^40 counts x 0.9765625 mJ = 1073741824 J, about 298 kWh
  const double expected = 0.9765625e-3 * (ENERGY_ROLLOVER + 1000);
  EXPECT_NEAR(joules, expected, expected * 1e-6);
  EXPECT_NEAR(watt_hours, expected / 3600.0, expected / 3600.0 * 1e-6);
}

// SLYS021A 8.1.2, Equation 7: Charge [C] = CURRENT_LSB x CHARGE
TEST(INA2XXTest, ChargeAfterOverflowIsInCoulombs) {
  FakeINA228 chip;
  chip.setup();
  chip.registers[RegisterMap::REG_DIAG_ALRT] = DIAG_CHARGEOF;
  ASSERT_TRUE(chip.diagnostics());
  chip.registers[RegisterMap::REG_CHARGE] = 1000;
  double coulombs = 0, amp_hours = 0;
  ASSERT_TRUE(chip.charge(coulombs, amp_hours));
  // 10 A / 2^19 per count
  const double expected = 10.0 / (1 << 19) * (CHARGE_ROLLOVER + 1000);
  EXPECT_NEAR(coulombs, expected, expected * 1e-6);
  EXPECT_NEAR(amp_hours, expected / 3600.0, expected / 3600.0 * 1e-6);
}

}  // namespace esphome::ina2xx_base::testing
