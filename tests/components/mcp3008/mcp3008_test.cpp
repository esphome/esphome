#include <gtest/gtest.h>

#include <array>
#include <cstdio>
#include <functional>

#include "esphome/components/mcp3008/mcp3008.h"

namespace esphome::mcp3008::testing {
namespace {

class TestPin : public GPIOPin {
 public:
  void setup() override {}
  void pin_mode(gpio::Flags flags) override {}
  gpio::Flags get_flags() const override { return gpio::FLAG_NONE; }
  size_t dump_summary(char *buffer, size_t len) const override { return snprintf(buffer, len, "test"); }
  bool digital_read() override { return this->on_read ? this->on_read() : this->level; }
  void digital_write(bool level) override {
    this->level = level;
    if (this->on_write)
      this->on_write(level);
  }

  bool level{false};
  std::function<bool()> on_read;
  std::function<void(bool)> on_write;
};

// An MCP3008 behind the software SPI bus, answering the 8-bit segment exchange of DS21295D Figure 6-1:
// the start bit, then SGL/DIFF and the channel, then the null bit, B9 and B8 and finally B7 to B0.
class MCP3008Test : public ::testing::Test {
 protected:
  void SetUp() override {
    this->cs_.level = true;
    this->cs_.on_write = [this](bool high) {
      if (!high)
        this->byte_index_ = this->bit_ = 0;
    };
    this->miso_.on_read = [this]() {
      uint8_t &sent = this->sent_[this->byte_index_ % 3];
      sent = sent << 1 | this->mosi_.level;
      if (this->byte_index_ == 1 && this->bit_ == 3)
        this->channel_ = sent & 0x07;  // SGL/DIFF and D2 to D0 are in
      const bool bit = (this->reply_byte_(this->byte_index_) >> (7 - this->bit_)) & 1;
      if (++this->bit_ == 8) {
        this->bit_ = 0;
        this->byte_index_++;
      }
      return bit;
    };
    this->spi_.set_clk(&this->clk_);
    this->spi_.set_mosi(&this->mosi_);
    this->spi_.set_miso(&this->miso_);
    this->spi_.call();
    this->adc_.set_spi_parent(&this->spi_);
    this->adc_.set_cs_pin(&this->cs_);
    this->adc_.setup();
  }
  void TearDown() override { this->adc_.spi_teardown(); }

  float read_(uint8_t channel, uint16_t code) {
    this->codes_[channel] = code;
    const float value = this->adc_.read_data(channel);
    EXPECT_EQ(this->sent_[0], 0x01);                 // start bit
    EXPECT_EQ(this->sent_[1], 0x80 | channel << 4);  // single-ended, channel
    return value;
  }

  uint8_t reply_byte_(uint8_t index) const {
    const uint16_t code = this->codes_[this->channel_];
    switch (index) {
      case 0:
        return 0xFF;  // DOUT stays high-impedance while the command goes in
      case 1:
        return 0xF8 | (code >> 8);  // null bit, then B9 and B8
      default:
        return code & 0xFF;
    }
  }

  spi::SPIComponent spi_;
  TestPin cs_, clk_, mosi_, miso_;
  MCP3008 adc_;
  std::array<uint16_t, 8> codes_{};
  std::array<uint8_t, 3> sent_{};
  uint8_t channel_{0};
  uint8_t bit_{0};
  uint8_t byte_index_{0};
};

}  // namespace

// DS21295D Equation 4-2: Digital Output Code = 1024 x VIN / VREF, so the fraction of VREF is the code over 1024
TEST_F(MCP3008Test, ReadsTheFractionOfTheReference) {
  EXPECT_FLOAT_EQ(this->read_(0, 0), 0.0f);
  EXPECT_FLOAT_EQ(this->read_(0, 512), 0.5f);
  EXPECT_FLOAT_EQ(this->read_(3, 256), 0.25f);
  EXPECT_FLOAT_EQ(this->read_(7, 0x3FF), 1023.0f / 1024.0f);
}

}  // namespace esphome::mcp3008::testing
