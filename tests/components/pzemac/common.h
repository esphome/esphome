#pragma once

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <optional>

#include "esphome/components/pzemac/pzemac.h"

namespace esphome::pzemac::testing {

// Non-zero high words exercise the meter's low-word-first register layout.
static constexpr std::array<uint16_t, 10> VALID_FRAME{2301, 4464, 1, 57920, 1, 12345, 1, 501, 97, 0};
static constexpr uint8_t READ_REQUEST[] = {0x04, 0x00, 0x00, 0x00, 0x0A};
static constexpr uint8_t SHORT_RESPONSE[] = {0x04, 0x02, 0x08, 0xFD};
static constexpr uint8_t RESET_REQUEST[] = {0x42};

struct RecordedSensor {
  sensor::Sensor value;
  unsigned updates{0};

  RecordedSensor() {
    this->value.add_on_state_callback([this](float) { this->updates++; });
  }
};

struct Harness {
  RecordedSensor voltage, current, power, energy, frequency, power_factor;
  PZEMAC meter;

  Harness() {
    this->meter.set_voltage_sensor(&this->voltage.value);
    this->meter.set_current_sensor(&this->current.value);
    this->meter.set_power_sensor(&this->power.value);
    this->meter.set_energy_sensor(&this->energy.value);
    this->meter.set_frequency_sensor(&this->frequency.value);
    this->meter.set_power_factor_sensor(&this->power_factor.value);
    this->meter.set_address(1);
    this->meter.set_update_interval(60000);
    this->meter.setup();
  }

  void poll_ok() { this->meter.on_read_input_registers(0, VALID_FRAME, std::nullopt); }

  void expect_updates(unsigned instantaneous, unsigned energy_updates) const {
    for (const auto *sensor : {&this->voltage, &this->current, &this->power, &this->frequency, &this->power_factor}) {
      EXPECT_EQ(sensor->updates, instantaneous);
    }
    EXPECT_EQ(this->energy.updates, energy_updates);
  }

  void expect_valid_readings() const {
    EXPECT_FLOAT_EQ(this->voltage.value.state, 230.1f);
    EXPECT_FLOAT_EQ(this->current.value.state, 70.0f);
    EXPECT_FLOAT_EQ(this->power.value.state, 12345.6f);
    EXPECT_FLOAT_EQ(this->energy.value.state, 77881.0f);
    EXPECT_FLOAT_EQ(this->frequency.value.state, 50.1f);
    EXPECT_FLOAT_EQ(this->power_factor.value.state, 0.97f);
  }

  void expect_zeros() const {
    for (const auto *sensor : {&this->voltage, &this->current, &this->power, &this->frequency, &this->power_factor}) {
      EXPECT_FLOAT_EQ(sensor->value.state, 0.0f);
    }
  }
};

}  // namespace esphome::pzemac::testing
