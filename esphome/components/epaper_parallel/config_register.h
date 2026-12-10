#pragma once

#include <cstddef>
#include <cstdint>

namespace esphome::epaper_parallel {

// Boards like the LilyGo T5-ePaper-S3 hold the panel control lines in a 74HCT4094 shift register instead of GPIOs:
// the source latch (LE), the gate start pulse (STV), OE, MODE and the panel power switches. Its data, clock and strobe
// inputs are lines of the LCD bus, so the register writes that latch each row are part of the line data.

// The register outputs, QP0 to QP7
static constexpr uint8_t CONFIG_LE = 1 << 0;
// Turns the panel's boost converter off
static constexpr uint8_t CONFIG_POWER_DISABLE = 1 << 1;
static constexpr uint8_t CONFIG_POS_POWER = 1 << 2;
static constexpr uint8_t CONFIG_NEG_POWER = 1 << 3;
// Active low
static constexpr uint8_t CONFIG_STV = 1 << 4;
// Also switches the battery voltage divider on the LilyGo board
static constexpr uint8_t CONFIG_POWER_ENABLE = 1 << 5;
static constexpr uint8_t CONFIG_MODE = 1 << 6;
static constexpr uint8_t CONFIG_OE = 1 << 7;

/// Builds the bus words that shift a value into the register and latch it onto the outputs.
class ConfigRegisterEncoder {
 public:
  // Bus words the register clock stays at each level: a 5 MHz clock at the default 20 MHz pixel clock, well inside
  // what a 74HCT4094 run at 3.3 V takes
  static constexpr size_t CLOCK_WORDS = 2;
  static constexpr size_t STROBE_WORDS = 2;
  static constexpr size_t WRITE_WORDS = 8 * 2 * CLOCK_WORDS + STROBE_WORDS;
  // Latching a row writes the register twice, with LE high and then low
  static constexpr size_t LATCH_WORDS = 2 * WRITE_WORDS;

  void set_bits(uint16_t data_bit, uint16_t clock_bit, uint16_t strobe_bit) {
    this->data_bit_ = data_bit;
    this->clock_bit_ = clock_bit;
    this->strobe_bit_ = strobe_bit;
  }

  /// Writes WRITE_WORDS bus words. The first bit shifted in ends up on QP7, so the bits go from the top down. The
  /// strobe only rises with the clock low, and the outputs keep their level while the next value shifts in.
  uint16_t *write(uint16_t *out, uint8_t value) const {
    for (int bit = 7; bit >= 0; bit--) {
      const uint16_t data = (value >> bit) & 1 ? this->data_bit_ : 0;
      for (size_t i = 0; i != CLOCK_WORDS; i++)
        *out++ = data;
      for (size_t i = 0; i != CLOCK_WORDS; i++)
        *out++ = data | this->clock_bit_;
    }
    for (size_t i = 0; i != STROBE_WORDS; i++)
      *out++ = this->strobe_bit_;
    return out;
  }

  /// Writes LATCH_WORDS bus words that pulse LE, with the other outputs at value.
  uint16_t *latch(uint16_t *out, uint8_t value) const {
    out = this->write(out, value | CONFIG_LE);
    return this->write(out, value & ~CONFIG_LE);
  }

 protected:
  uint16_t data_bit_{0};
  uint16_t clock_bit_{0};
  uint16_t strobe_bit_{0};
};

}  // namespace esphome::epaper_parallel
