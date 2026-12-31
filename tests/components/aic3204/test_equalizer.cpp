#ifdef USE_HOST

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <vector>
#include "esphome/components/aic3204/aic3204.h"
#include "esphome/core/application.h"

namespace esphome::aic3204::testing {

static constexpr uint8_t PAGES = 65;

// Two filters with a different value in each register
static constexpr AIC3204EqualizerFilter FILTERS[] = {
    {5700.0f, -12.0f, 2.0f, {1, 2, 3, 0, 5, 6, 7, 0, 9, 10, 11, 0, 13, 14, 15, 0, 17, 18, 19}},
    {100.0f, -3.0f, 1.0f, {21, 22, 23, 0, 25, 26, 27, 0, 29, 30, 31, 0, 33, 34, 35, 0, 37, 38, 39}},
};

static uint8_t biquad_reg(bool right, uint8_t biquad) {
  return (right ? AIC3204_DACR_BIQUAD_A : AIC3204_DACL_BIQUAD_A) + biquad * AIC3204_BIQUAD_SIZE;
}

// The register file of the chip with the double-buffered DAC coefficients of section 2.4.5.3 of the TI manual
class CodecBus final : public i2c::I2CBus {
 public:
  std::array<std::array<uint8_t, 128>, PAGES> regs{};
  std::vector<uint8_t> pages;  // The page of each write to a register other than the page register
  bool clock{true};
  bool clock_starts_after_read{false};
  bool fail{false};
  bool buffer_b{false};
  bool locked_write{false};

  CodecBus() { this->reset(); }

  void reset() {
    this->regs = {};
    this->buffer_b = false;
    for (uint8_t page : {AIC3204_PAGE_DAC_BUFFER_A, AIC3204_PAGE_DAC_BUFFER_B}) {
      for (uint8_t biquad = 0; biquad < 3; biquad++) {
        for (uint8_t right = 0; right < 2; right++) {
          uint8_t *first = &this->regs[page + right][biquad_reg(right, biquad)];
          first[0] = 0x7F;
          first[1] = first[2] = 0xFF;
        }
      }
    }
  }

  bool powered() const { return (this->regs[0][AIC3204_DAC_CH_SET1] & 0xC0) != 0; }

  // Play one sample: a waiting switch happens now
  void run() {
    uint8_t &control = this->regs[AIC3204_PAGE_DAC_BUFFER_A][AIC3204_DAC_ADAPTIVE];
    constexpr uint8_t switching = AIC3204_DAC_ADAPTIVE_ENABLE | AIC3204_DAC_ADAPTIVE_SWITCH;
    if (!this->clock || !this->powered() || (control & switching) != switching)
      return;
    this->buffer_b = !this->buffer_b;
    control &= ~AIC3204_DAC_ADAPTIVE_SWITCH;
  }

  // The registers of one biquad in the buffer that plays
  std::vector<uint8_t> playing(bool right, uint8_t biquad) const {
    const uint8_t page = (this->buffer_b ? AIC3204_PAGE_DAC_BUFFER_B : AIC3204_PAGE_DAC_BUFFER_A) + right;
    const auto *first = &this->regs[page][biquad_reg(right, biquad)];
    return {first, first + sizeof(AIC3204EqualizerFilter::coefficients)};
  }

  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    if (this->fail)
      return i2c::ERROR_NOT_ACKNOWLEDGED;
    const uint8_t reg = data[0];
    for (size_t i = 1; i < size; i++)
      this->write_(reg + i - 1, data[i]);
    for (size_t i = 0; i < out_size; i++)
      out[i] = this->regs[this->page_][reg + i];
    if (out_size == 1 && this->page_ == AIC3204_PAGE_DAC_BUFFER_A && reg == AIC3204_DAC_ADAPTIVE)
      out[0] = (out[0] & ~AIC3204_DAC_ADAPTIVE_BUFFER_B) | (this->buffer_b ? AIC3204_DAC_ADAPTIVE_BUFFER_B : 0);
    if (out_size != 0 && this->clock_starts_after_read)
      this->clock = true;
    this->run();
    return i2c::ERROR_OK;
  }

 protected:
  void write_(uint8_t reg, uint8_t value) {
    if (reg == AIC3204_PAGE_CTRL) {
      this->page_ = value;
      return;
    }
    this->pages.push_back(this->page_);
    if (this->page_ == 0 && reg == AIC3204_SW_RST) {
      this->reset();
      return;
    }
    if (this->page_ >= AIC3204_PAGE_DAC_BUFFER_A && reg >= 8 && this->powered())
      this->locked_write = true;
    this->regs[this->page_][reg] = value;
  }

  uint8_t page_{0};
};

static const std::vector<uint8_t> FLAT = {0x7F, 0xFF, 0xFF, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};

class AIC3204EqualizerTest : public ::testing::Test {
 protected:
  AIC3204EqualizerTest() {
    this->dac_.set_i2c_bus(&this->bus_);
    this->dac_.set_i2c_address(0x18);
  }

  ~AIC3204EqualizerTest() override { App.scheduler.call(millis()); }

  void power_up_() {
    delay(2600);
    App.scheduler.call(millis());
    ASSERT_TRUE(this->bus_.powered());
  }

  void expect_playing_(bool filters) {
    for (bool right : {false, true}) {
      for (uint8_t i = 0; i < 2; i++) {
        const auto &bytes = FILTERS[i].coefficients;
        EXPECT_EQ(this->bus_.playing(right, i), filters ? std::vector<uint8_t>(bytes, bytes + sizeof(bytes)) : FLAT);
      }
      EXPECT_EQ(this->bus_.playing(right, 2), FLAT);
    }
    EXPECT_FALSE(this->bus_.locked_write);
  }

  CodecBus bus_;
  AIC3204 dac_;
};

TEST_F(AIC3204EqualizerTest, WithoutFiltersOnlyPages0And1AreWritten) {
  this->dac_.setup();
  this->power_up_();
  EXPECT_LE(*std::max_element(this->bus_.pages.begin(), this->bus_.pages.end()), 1);
}

TEST_F(AIC3204EqualizerTest, StartsWithTheSelectedState) {
  this->dac_.set_equalizer_filters(FILTERS, 2);
  for (bool enabled : {true, false}) {
    this->dac_.setup();
    this->dac_.set_equalizer(enabled);
    this->power_up_();
    this->expect_playing_(enabled);
    this->dac_.set_equalizer(!enabled);
    this->expect_playing_(!enabled);
    this->dac_.set_equalizer(!enabled);
    this->expect_playing_(!enabled);
    this->dac_.set_equalizer(enabled);
    this->expect_playing_(enabled);
  }
}

TEST_F(AIC3204EqualizerTest, LastStateWinsWhileTheClockIsStopped) {
  this->dac_.set_equalizer_filters(FILTERS, 2);
  this->dac_.setup();
  this->power_up_();
  this->bus_.clock = false;
  this->dac_.set_equalizer(false);
  this->dac_.set_equalizer(true);
  this->bus_.clock = true;
  this->bus_.run();
  this->expect_playing_(true);

  this->bus_.clock = false;
  this->dac_.set_equalizer(false);
  this->dac_.set_equalizer(true);
  this->dac_.set_equalizer(false);
  this->bus_.clock = true;
  this->bus_.run();
  this->expect_playing_(false);
}

TEST_F(AIC3204EqualizerTest, ClockStartsDuringASwitch) {
  this->dac_.set_equalizer_filters(FILTERS, 2);
  this->dac_.setup();
  this->power_up_();
  for (bool enabled : {true, false}) {
    this->dac_.set_equalizer(enabled);
    this->bus_.clock = false;
    this->dac_.set_equalizer(!enabled);
    this->bus_.clock_starts_after_read = true;
    this->dac_.set_equalizer(enabled);
    this->bus_.clock_starts_after_read = false;
    this->expect_playing_(enabled);
  }
}

TEST_F(AIC3204EqualizerTest, FailedSwitchSetsAWarningAndCanBeRepeated) {
  this->dac_.set_equalizer_filters(FILTERS, 2);
  this->dac_.setup();
  this->power_up_();
  this->bus_.fail = true;
  EXPECT_FALSE(this->dac_.set_equalizer(false));
  EXPECT_TRUE(this->dac_.status_has_warning());
  this->bus_.fail = false;
  this->expect_playing_(true);
  EXPECT_TRUE(this->dac_.set_equalizer(false));
  EXPECT_FALSE(this->dac_.status_has_warning());
  this->expect_playing_(false);
}

TEST_F(AIC3204EqualizerTest, VolumeAndMuteWorkAfterASwitch) {
  this->dac_.set_equalizer_filters(FILTERS, 2);
  this->dac_.setup();
  this->power_up_();
  this->dac_.set_equalizer(false);
  this->dac_.set_volume(1.0f);
  this->dac_.set_mute_on();
  EXPECT_EQ(this->bus_.regs[0][AIC3204_DACL_VOL_D], 48);
  EXPECT_EQ(this->bus_.regs[0][AIC3204_DAC_CH_SET2], 0x0C);
}

}  // namespace esphome::aic3204::testing

#endif  // USE_HOST
