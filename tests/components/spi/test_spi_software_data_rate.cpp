#include <gtest/gtest.h>

#include <algorithm>

#include "esphome/components/spi/spi.h"
#include "esphome/core/hal.h"

namespace esphome::spi::testing {

static constexpr uint32_t TEST_DATA_RATE = 10000;

static void wait_cycles(uint32_t cycles) {
  const uint32_t start = arch_get_cpu_cycle_count();
  while (arch_get_cpu_cycle_count() - start < cycles)
    continue;
}

/// Every other edge comes late, as if an interrupt delayed it.
class LateClockPin : public NullPin {
 public:
  void digital_write(bool value) override {
    const uint32_t half_period = arch_get_cpu_freq_hz() / TEST_DATA_RATE / 2;
    if (value)
      wait_cycles(half_period / 2);
    const uint32_t now = arch_get_cpu_cycle_count();
    if (value != this->level_)
      this->shortest_ = std::min(this->shortest_, now - this->last_write_);
    this->level_ = value;
    this->last_write_ = now;
  }
  /// The shortest time between two edges, in cycles.
  uint32_t shortest() const { return this->shortest_; }
  void forget() { this->shortest_ = UINT32_MAX; }

 protected:
  uint32_t last_write_{0};
  uint32_t shortest_{UINT32_MAX};
  bool level_{false};
};

class TimedDevice : public SPIDevice<BIT_ORDER_MSB_FIRST, CLOCK_POLARITY_LOW, CLOCK_PHASE_LEADING, DATA_RATE_1MHZ> {
 public:
  void attach(SPIComponent *bus, SPIMode mode) {
    this->set_spi_parent(bus);
    this->set_mode(mode);
    this->set_data_rate(TEST_DATA_RATE);
    this->spi_setup();
  }
  uint32_t cycles_for_one_byte() {
    const uint32_t start = arch_get_cpu_cycle_count();
    this->enable();
    this->write_byte(0xA5);
    this->disable();
    return arch_get_cpu_cycle_count() - start;
  }
};

class SPISoftwareDataRate : public ::testing::TestWithParam<SPIMode> {};

TEST_P(SPISoftwareDataRate, IsNeverExceeded) {
  const uint32_t cycles_per_byte = arch_get_cpu_freq_hz() / TEST_DATA_RATE * 8;
  LateClockPin clk;
  SPIComponent bus;
  bus.set_clk(&clk);
  bus.call();
  TimedDevice device;
  device.attach(&bus, GetParam());
  ASSERT_TRUE(device.spi_is_ready());

  EXPECT_GE(device.cycles_for_one_byte(), cycles_per_byte) << "first byte";
  // A pause must not be made up for with faster bits. delay() would not move the cycle counter here.
  wait_cycles(cycles_per_byte);
  clk.forget();  // The setup left the clock high, also if a device needs it low
  EXPECT_GE(device.cycles_for_one_byte(), cycles_per_byte) << "after a pause";
  EXPECT_GE(clk.shortest(), cycles_per_byte / 16) << "between two edges";

  device.spi_teardown();
}

INSTANTIATE_TEST_SUITE_P(Modes, SPISoftwareDataRate, ::testing::Values(MODE0, MODE1, MODE2, MODE3));

}  // namespace esphome::spi::testing
