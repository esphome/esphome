#pragma once

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <deque>

#include "esphome/components/cs5460a/cs5460a.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/spi/spi.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"

namespace esphome::cs5460a {

// The chip's 24-bit registers behind its serial commands: a register write is the command and three bytes, a read
// clocks the three bytes out with the following transfers. A reset in CONFIG brings it back to K = 1, and writing ones
// to STATUS clears those bits.
class RegisterDelegate final : public spi::SPIDelegate {
 public:
  void begin_transaction() override {}
  void end_transaction() override {}

  void write_array(const uint8_t *data, size_t length) override {
    for (size_t i = 0; i < length; i++)
      this->write_(data[i]);
  }

  uint8_t transfer(uint8_t data) override {
    if (this->out_.empty())
      return 0;
    uint8_t value = this->out_.front();
    this->out_.pop_front();
    return value;
  }

  std::array<uint32_t, 32> registers{};

 protected:
  void write_(uint8_t byte) {
    if (this->pending_ > 0) {
      this->value_ = (this->value_ << 8) | byte;
      if (--this->pending_ == 0)
        this->store_(this->address_, this->value_);
      return;
    }
    if ((byte & 0xC1) == CMD_WRITE) {
      this->address_ = (byte >> 1) & 0x1F;
      this->value_ = 0;
      this->pending_ = 3;
    } else if ((byte & 0xC1) == CMD_READ) {
      uint32_t value = this->registers[(byte >> 1) & 0x1F];
      this->out_ = {static_cast<uint8_t>(value >> 16), static_cast<uint8_t>(value >> 8), static_cast<uint8_t>(value)};
    }
  }

  void store_(uint8_t address, uint32_t value) {
    if (address == REG_CONFIG && (value & (1 << 7))) {
      this->registers[REG_CONFIG] = 0x000001;
    } else if (address == REG_STATUS) {
      this->registers[REG_STATUS] &= ~value;
    } else {
      this->registers[address] = value;
    }
  }

  uint8_t address_{0};
  uint32_t value_{0};
  int pending_{0};
  std::deque<uint8_t> out_;
};

class CS5460ATestAccess {
 public:
  explicit CS5460ATestAccess(CS5460APGAGain pga_gain) {
    // spi_setup() keeps a delegate that is already there
    this->chip.delegate_ = &this->spi;
    this->chip.set_spi_parent(&this->bus);
    this->chip.set_samples(4000);
    this->chip.set_phase_offset(0);
    this->chip.set_pga_gain(pga_gain);
    this->chip.set_gains(0.001f, 0.001f);
    this->chip.set_hpf_enable(true, true);
    this->chip.set_pulse_energy_wh(10.0f);
    this->chip.set_current_sensor(&this->current);
    this->chip.set_power_sensor(&this->power);
  }

  // The next status check must not run on a chip that is gone
  ~CS5460ATestAccess() { this->chip.cancel_timeout(static_cast<uint32_t>(0)); }

  // Sets up the chip, then lets one computation cycle (4000 samples, about 1 s) finish with the given results
  void measure(uint32_t irms, uint32_t energy) {
    this->chip.setup();
    this->spi.registers[REG_IRMS] = irms;
    this->spi.registers[REG_E] = energy;
    this->spi.registers[REG_STATUS] = 1 << 23;  // DRDY
    delay(1000);
    App.scheduler.call(millis());
  }

  RegisterDelegate spi;
  spi::SPIComponent bus;
  sensor::Sensor current;
  sensor::Sensor power;
  CS5460AComponent chip;
};

}  // namespace esphome::cs5460a
