#include <gtest/gtest.h>

#include <array>

#include "esphome/components/power_supply/power_supply.h"
#include "esphome/components/spi/spi.h"
#include "esphome/components/spi_led_strip/spi_led_strip.h"

namespace esphome::spi_led_strip::testing {

namespace {

constexpr uint16_t NUM_LEDS = 3;

// Records the level of the power supply's enable pin
class LevelPin : public GPIOPin {
 public:
  void setup() override {}
  void pin_mode(gpio::Flags flags) override {}
  gpio::Flags get_flags() const override { return gpio::Flags::FLAG_OUTPUT; }
  bool digital_read() override { return this->level; }
  void digital_write(bool value) override { this->level = value; }
  size_t dump_summary(char *buffer, size_t len) const override {
    if (len > 0)
      buffer[0] = '\0';
    return 0;
  }

  bool level{false};
};

class SpiLedStripPowerSupply : public ::testing::Test {
 protected:
  void SetUp() override {
    this->supply_.set_pin(&this->pin_);
    this->supply_.set_enable_time(0);
    this->supply_.set_keep_on_time(0);
    // A bus that was never set up hands out the null delegate, so frames go nowhere
    this->strip_.set_spi_parent(&this->bus_);
    this->strip_.set_buffer(this->buffer_.data());
    this->strip_.set_power_supply(&this->supply_);
    this->strip_.setup();
  }

  LevelPin pin_;
  power_supply::PowerSupply supply_;
  spi::SPIComponent bus_;
  alignas(4) std::array<uint8_t, buffer_bytes(NUM_LEDS)> buffer_{};
  SpiLedStrip strip_{NUM_LEDS};
};

}  // namespace

TEST_F(SpiLedStripPowerSupply, LitFrameRequestsPowerSupply) {
  this->strip_[1] = Color(255, 0, 0);
  this->strip_.write_state(nullptr);

  EXPECT_TRUE(this->supply_.is_enabled());
  EXPECT_TRUE(this->pin_.level);
}

TEST_F(SpiLedStripPowerSupply, DarkFrameReleasesPowerSupply) {
  this->strip_[1] = Color(255, 0, 0);
  this->strip_.write_state(nullptr);
  ASSERT_TRUE(this->supply_.is_enabled());

  this->strip_.all() = Color::BLACK;
  this->strip_.write_state(nullptr);

  EXPECT_FALSE(this->supply_.is_enabled());
}

TEST_F(SpiLedStripPowerSupply, DarkFrameDoesNotRequestPowerSupply) {
  this->strip_.all() = Color::BLACK;
  this->strip_.write_state(nullptr);

  EXPECT_FALSE(this->supply_.is_enabled());
  EXPECT_FALSE(this->pin_.level);
}

}  // namespace esphome::spi_led_strip::testing
