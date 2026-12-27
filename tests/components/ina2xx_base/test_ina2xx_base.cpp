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

static constexpr double CURRENT_LSB = 10.0 / (1 << 19);  // set_max_current_a(10) on an INA228

struct OverflowCase {
  const char *name;
  uint16_t diag_bit;
  RegisterMap reg;
  uint64_t rollover;
  // SLYS021A 8.1.2: Energy [J] = 16 x 3.2 x CURRENT_LSB x ENERGY, Charge [C] = CURRENT_LSB x CHARGE
  double units_per_lsb;
  bool (FakeINA228::*read)(double &, double &);
};

// SLYS021A 8.1.2: on overflow the register rolls over and starts from zero, so each overflow adds
// 2^40 (energy) or 2^39 (charge) counts, which have to be scaled like the register itself.
TEST(INA2XXTest, AccumulatorAfterOverflowIsScaled) {
  static constexpr OverflowCase CASES[] = {
      {"energy", DIAG_ENERGYOF, RegisterMap::REG_ENERGY, ENERGY_ROLLOVER, 51.2, &FakeINA228::energy},
      {"charge", DIAG_CHARGEOF, RegisterMap::REG_CHARGE, CHARGE_ROLLOVER, 1.0, &FakeINA228::charge},
  };
  for (const auto &c : CASES) {
    SCOPED_TRACE(c.name);
    FakeINA228 chip;
    chip.setup();
    chip.registers[RegisterMap::REG_DIAG_ALRT] = c.diag_bit;
    ASSERT_TRUE(chip.diagnostics());
    chip.registers[c.reg] = 1000;
    double si = 0, per_hour = 0;
    ASSERT_TRUE((chip.*c.read)(si, per_hour));
    const double expected = c.units_per_lsb * CURRENT_LSB * (c.rollover + 1000);
    EXPECT_NEAR(si, expected, expected * 1e-6);
    EXPECT_NEAR(per_hour, expected / 3600.0, expected / 3600.0 * 1e-6);
  }
}

}  // namespace esphome::ina2xx_base::testing
