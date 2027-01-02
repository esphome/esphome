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
  static constexpr double ROLLOVER = CHARGE_ROLLOVER;
  static constexpr double READING = REGISTER_COUNTS;
  struct Step {
    uint64_t raw;
    bool overflow;  // since the previous reading
    double counts;
  };
  static constexpr Step STEPS[] = {
      {NEGATIVE_COUNTS, false, -READING},
      {NEGATIVE_COUNTS, true, -ROLLOVER - READING},
      // Already charging again when the overflow is noticed: the last reading still decides
      {REGISTER_COUNTS, true, -2 * ROLLOVER + READING},
      // Overflows in the positive direction take the count back up
      {REGISTER_COUNTS, true, -ROLLOVER + READING},
  };
  FakeINA228 chip;
  chip.setup();
  double coulombs = 0, amp_hours = 0;

  auto expect_step = [&](const Step &step) {
    chip.registers[RegisterMap::REG_DIAG_ALRT] = step.overflow ? DIAG_CHARGEOF : 0;
    chip.registers[RegisterMap::REG_CHARGE] = step.raw;
    EXPECT_TRUE(chip.diagnostics());
    EXPECT_TRUE(chip.charge(coulombs, amp_hours));
    const double expected = CURRENT_LSB * step.counts;
    EXPECT_NEAR(coulombs, expected, std::abs(expected) * FLOAT_TOLERANCE);
    EXPECT_NEAR(amp_hours, expected / 3600.0, std::abs(expected) / 3600.0 * FLOAT_TOLERANCE);
  };

  for (size_t i = 0; i < std::size(STEPS); i++) {
    SCOPED_TRACE(i);
    expect_step(STEPS[i]);
  }

  // A reset also forgets the direction of the last reading
  ASSERT_TRUE(chip.reset_energy_counters());
  expect_step({REGISTER_COUNTS, true, ROLLOVER + READING});
}

// SLYS021A, ADC_CONFIG register: MODE bit 0 = bus voltage, bit 1 = shunt voltage, bit 2 = temperature, bit 3 =
// continuous
TEST(INA2XXTest, AdcConvertsOnlyWhatTheSensorsNeed) {
  struct ModeCase {
    const char *name;
    void (FakeINA228::*set_sensor)(sensor::Sensor *);
    uint16_t mode;
  };
  static constexpr ModeCase CASES[] = {
      {"bus_voltage", &FakeINA228::set_bus_voltage_sensor, 0x9},
      {"shunt_voltage", &FakeINA228::set_shunt_voltage_sensor, 0xA},
      {"current", &FakeINA228::set_current_sensor, 0xA},
      {"charge", &FakeINA228::set_charge_sensor, 0xA},
      {"charge_coulombs", &FakeINA228::set_charge_coulombs_sensor, 0xA},
      {"power", &FakeINA228::set_power_sensor, 0xB},
      {"energy", &FakeINA228::set_energy_sensor, 0xB},
      {"energy_joules", &FakeINA228::set_energy_joules_sensor, 0xB},
      {"temperature", &FakeINA228::set_temperature_sensor, 0xC},
  };
  for (const auto &c : CASES) {
    SCOPED_TRACE(c.name);
    sensor::Sensor sensor;
    FakeINA228 chip;
    (chip.*c.set_sensor)(&sensor);
    chip.setup();
    EXPECT_EQ(chip.registers[RegisterMap::REG_ADC_CONFIG] >> 12, c.mode);

    // Compensating the shunt needs the die temperature as well
    chip.set_shunt_tempco(50);
    chip.setup();
    EXPECT_EQ(chip.registers[RegisterMap::REG_ADC_CONFIG] >> 12, c.mode | 0x4);
  }
}

}  // namespace esphome::ina2xx_base::testing
