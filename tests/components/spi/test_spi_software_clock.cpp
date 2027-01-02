#include <gtest/gtest.h>

#include "esphome/components/spi/spi.h"

namespace esphome::spi::testing {

/// Counts the clock edges that a device sees while it is selected.
struct EdgeCounter {
  bool clock{false};
  bool is_selected{false};
  int edges{0};
};

class CountedPin : public GPIOPin {
 public:
  explicit CountedPin(EdgeCounter &counter) : counter_(counter) {}
  void setup() override {}
  void pin_mode(gpio::Flags flags) override {}
  gpio::Flags get_flags() const override { return gpio::FLAG_OUTPUT; }
  bool digital_read() override { return false; }

 protected:
  EdgeCounter &counter_;
};

class CountedClockPin : public CountedPin {
 public:
  using CountedPin::CountedPin;
  void digital_write(bool value) override {
    if (this->counter_.is_selected && value != this->counter_.clock)
      this->counter_.edges++;
    this->counter_.clock = value;
  }
};

class CountedSelectPin : public CountedPin {
 public:
  using CountedPin::CountedPin;
  void digital_write(bool value) override { this->counter_.is_selected = !value; }
};

class ClockedDevice : public SPIDevice<BIT_ORDER_MSB_FIRST, CLOCK_POLARITY_LOW, CLOCK_PHASE_LEADING, DATA_RATE_1MHZ> {
 public:
  void attach(SPIComponent *bus, SPIMode mode) {
    this->set_spi_parent(bus);
    this->set_mode(mode);
    this->spi_setup();
  }
  void read_one_byte() {
    this->enable();
    this->read_byte();
    this->disable();
  }
};

class SPISoftwareClock : public ::testing::TestWithParam<SPIMode> {};

TEST_P(SPISoftwareClock, ADeviceSeesOnlyTheEdgesOfItsData) {
  EdgeCounter counter;
  CountedClockPin clk{counter};
  CountedSelectPin cs{counter};
  SPIComponent bus;
  bus.set_clk(&clk);
  bus.call();
  ClockedDevice device, other;
  device.set_cs_pin(&cs);
  device.attach(&bus, GetParam());
  other.attach(&bus, Utility::get_polarity(GetParam()) == CLOCK_POLARITY_LOW ? MODE3 : MODE0);

  device.read_one_byte();
  EXPECT_EQ(counter.edges, 16) << "after setup";

  other.read_one_byte();
  counter.edges = 0;
  device.read_one_byte();
  EXPECT_EQ(counter.edges, 16) << "after a device with the other clock polarity";

  device.spi_teardown();
  other.spi_teardown();
}

INSTANTIATE_TEST_SUITE_P(Modes, SPISoftwareClock, ::testing::Values(MODE0, MODE1, MODE2, MODE3));

}  // namespace esphome::spi::testing
