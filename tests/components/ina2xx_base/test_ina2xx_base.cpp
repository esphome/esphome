#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <cstdint>

#include "esphome/components/ina2xx_base/ina2xx_base.h"

namespace esphome::ina2xx_base::testing {

static constexpr uint16_t DIAG_CHARGEOF = 1 << 10;
static constexpr uint16_t DIAG_ENERGYOF = 1 << 11;
static constexpr uint64_t ENERGY_ROLLOVER = uint64_t{1} << 40;
static constexpr uint64_t CHARGE_ROLLOVER = uint64_t{1} << 39;
// Positive in the 40-bit signed charge register too
static constexpr uint64_t REGISTER_COUNTS = uint64_t{1} << 38;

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
// The driver multiplies float scale factors, so results match to float precision only
static constexpr double FLOAT_TOLERANCE = 1e-6;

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
    // Large enough that dropping the register reading would fail the overflow check
    chip.registers[c.reg] = REGISTER_COUNTS;
    double si = 0, per_hour = 0;
    ASSERT_TRUE((chip.*c.read)(si, per_hour));
    const double before = c.units_per_lsb * CURRENT_LSB * REGISTER_COUNTS;
    EXPECT_NEAR(si, before, before * FLOAT_TOLERANCE);
    EXPECT_NEAR(per_hour, before / 3600.0, before / 3600.0 * FLOAT_TOLERANCE);

    chip.registers[RegisterMap::REG_DIAG_ALRT] = c.diag_bit;
    ASSERT_TRUE(chip.diagnostics());
    ASSERT_TRUE((chip.*c.read)(si, per_hour));
    const double after = c.units_per_lsb * CURRENT_LSB * (c.rollover + REGISTER_COUNTS);
    EXPECT_NEAR(si, after, after * FLOAT_TOLERANCE);
    EXPECT_NEAR(per_hour, after / 3600.0, after / 3600.0 * FLOAT_TOLERANCE);
  }
}

// CHARGE is signed, so a battery that keeps discharging overflows in the negative direction.
TEST(INA2XXTest, ChargeOverflowFollowsTheDirectionOfTheLastReading) {
  static constexpr uint64_t REGISTER_MASK = (uint64_t{1} << 40) - 1;
  static constexpr uint64_t NEGATIVE_COUNTS = (0 - REGISTER_COUNTS) & REGISTER_MASK;
  FakeINA228 chip;
  chip.setup();
  double coulombs = 0, amp_hours = 0;

  // One reading of the register, with or without an overflow since the previous one
  auto expect_counts = [&](uint64_t raw, bool overflow, double counts) {
    chip.registers[RegisterMap::REG_DIAG_ALRT] = overflow ? DIAG_CHARGEOF : 0;
    chip.registers[RegisterMap::REG_CHARGE] = raw;
    ASSERT_TRUE(chip.diagnostics());
    ASSERT_TRUE(chip.charge(coulombs, amp_hours));
    const double expected = CURRENT_LSB * counts;
    EXPECT_NEAR(coulombs, expected, std::abs(expected) * FLOAT_TOLERANCE);
    EXPECT_NEAR(amp_hours, expected / 3600.0, std::abs(expected) / 3600.0 * FLOAT_TOLERANCE);
  };

  const double rollover = CHARGE_ROLLOVER;
  const double reading = REGISTER_COUNTS;
  expect_counts(NEGATIVE_COUNTS, false, -reading);
  expect_counts(NEGATIVE_COUNTS, true, -rollover - reading);
  // Already charging again when the overflow is noticed: the last reading still decides
  expect_counts(REGISTER_COUNTS, true, -2 * rollover + reading);
  // Overflows in the positive direction take the count back up
  expect_counts(REGISTER_COUNTS, true, -rollover + reading);

  // Overflow between the two register reads: CHARGE is zero before the flag is seen, the direction is kept
  expect_counts(NEGATIVE_COUNTS, false, -rollover - reading);
  expect_counts(0, false, -rollover);
  expect_counts(NEGATIVE_COUNTS, true, -2 * rollover - reading);

  ASSERT_TRUE(chip.reset_energy_counters());
  expect_counts(REGISTER_COUNTS, true, rollover + reading);
}

}  // namespace esphome::ina2xx_base::testing
