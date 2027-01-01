#include <gtest/gtest.h>

#include "esphome/components/spi/spi.h"
#include "esphome/core/hal.h"

namespace esphome::spi::testing {

static constexpr uint32_t TEST_DATA_RATE = 10000;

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
  NullPin clk;
  SPIComponent bus;
  bus.set_clk(&clk);
  bus.call();
  TimedDevice device;
  device.attach(&bus, GetParam());
  ASSERT_TRUE(device.spi_is_ready());

  EXPECT_GE(device.cycles_for_one_byte(), cycles_per_byte) << "first byte";
  // A pause must not be made up for with faster bits. delay() would not move the cycle counter here.
  const uint32_t pause_start = arch_get_cpu_cycle_count();
  while (arch_get_cpu_cycle_count() - pause_start < cycles_per_byte)
    continue;
  EXPECT_GE(device.cycles_for_one_byte(), cycles_per_byte) << "after a pause";

  device.spi_teardown();
}

INSTANTIATE_TEST_SUITE_P(Modes, SPISoftwareDataRate, ::testing::Values(MODE0, MODE1, MODE2, MODE3));

}  // namespace esphome::spi::testing
