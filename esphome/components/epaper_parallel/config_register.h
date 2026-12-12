#pragma once

#include <cstddef>
#include <cstdint>

namespace esphome::epaper_parallel {

// Boards like the LilyGo T5-ePaper-S3 hold the panel control lines in a 74HCT4094 shift register instead of GPIOs:
// the source latch (LE), the gate start pulse (STV), OE, MODE and the panel power switch. Its data, clock and strobe
// inputs are lines of the LCD bus, so the register writes that latch each row are part of the line data.

// The register outputs, QP0 to QP7
static constexpr uint8_t CONFIG_LE = 1 << 0;
// QP1 to QP3 are named for the panel supplies, but are not connected on the LilyGo board v2.3 and v2.4
static constexpr uint8_t CONFIG_POWER_DISABLE = 1 << 1;
static constexpr uint8_t CONFIG_POS_POWER = 1 << 2;
static constexpr uint8_t CONFIG_NEG_POWER = 1 << 3;
// Active low
static constexpr uint8_t CONFIG_STV = 1 << 4;
// Switches the panel supply: its boost converter, VDD and, on the LilyGo board, the blue LED
static constexpr uint8_t CONFIG_POWER_ENABLE = 1 << 5;
static constexpr uint8_t CONFIG_MODE = 1 << 6;
static constexpr uint8_t CONFIG_OE = 1 << 7;

// The LCD bus lines of the register inputs
static constexpr size_t CONFIG_DATA_LINE = 10;
static constexpr size_t CONFIG_CLOCK_LINE = 11;
static constexpr size_t CONFIG_STROBE_LINE = 12;

/// Builds the bus words that drive the register.
class ConfigRegister {
 public:
  static constexpr uint16_t DATA_BIT = 1 << CONFIG_DATA_LINE;
  static constexpr uint16_t CLOCK_BIT = 1 << CONFIG_CLOCK_LINE;
  static constexpr uint16_t STROBE_BIT = 1 << CONFIG_STROBE_LINE;
  // Bus words the register clock stays at each level: a 5 MHz clock at the default 20 MHz pixel clock, well inside
  // what a 74HCT4094 run at 3.3 V takes
  static constexpr size_t CLOCK_WORDS = 2;
  static constexpr size_t STROBE_WORDS = 2;
  static constexpr size_t WRITE_WORDS = 8 * 2 * CLOCK_WORDS + STROBE_WORDS;
  // Latching a row writes the register twice, with LE high and then low
  static constexpr size_t LATCH_WORDS = 2 * WRITE_WORDS;
  // The pixel words of the first line need room for a write that ends halfway through the CKV pulse
  static constexpr size_t MIN_LINE_WORDS_BEFORE_STROBE = WRITE_WORDS - STROBE_WORDS;

  /// Writes WRITE_WORDS bus words. The first bit shifted in ends up on QP7, so the bits go from the top down. The
  /// strobe only rises with the clock low, and the outputs keep their level while the next value shifts in.
  static uint16_t *write(uint16_t *out, uint8_t value) {
    for (int bit = 7; bit >= 0; bit--) {
      const uint16_t data = (value >> bit) & 1 ? DATA_BIT : 0;
      for (size_t i = 0; i != CLOCK_WORDS; i++)
        *out++ = data;
      for (size_t i = 0; i != CLOCK_WORDS; i++)
        *out++ = data | CLOCK_BIT;
    }
    for (size_t i = 0; i != STROBE_WORDS; i++)
      *out++ = STROBE_BIT;
    return out;
  }

  /// Writes LATCH_WORDS bus words that pulse LE, with the other outputs at value.
  static uint16_t *latch(uint16_t *out, uint8_t value) {
    out = write(out, value | CONFIG_LE);
    return write(out, value & ~CONFIG_LE);
  }

  /// Writes the LATCH_WORDS + line_words bus words of the first line of a frame, which starts the gate scan: the
  /// latch with STV active, then pixel words with no pixel data, CKV high for the last ckv_high_clocks of them, and
  /// a write that ends STV halfway through that CKV pulse. The gate driver takes no start pulse when STV ends after
  /// CKV falls, and the panel then gives no drive at all; the LilyGo driver also ends it inside the pulse. value is
  /// the register value with STV inactive; the caller checks that line_words - ckv_high_clocks / 2 is at least
  /// MIN_LINE_WORDS_BEFORE_STROBE.
  static uint16_t *first_line(uint16_t *out, size_t line_words, size_t ckv_high_clocks, uint8_t value,
                              uint16_t pixel_bits, uint16_t ckv_bit) {
    out = latch(out, value & ~CONFIG_STV);
    const size_t ckv_start = line_words - ckv_high_clocks;
    for (size_t x = 0; x != line_words; x++)
      out[x] = pixel_bits | (x >= ckv_start ? ckv_bit : 0);
    uint16_t words[WRITE_WORDS];
    write(words, value | CONFIG_STV);
    const size_t first = ckv_start + ckv_high_clocks / 2 - MIN_LINE_WORDS_BEFORE_STROBE;
    for (size_t i = 0; i != WRITE_WORDS; i++)
      out[first + i] |= words[i];
    return out + line_words;
  }
};

// display.py checks the line width against its own copy of this value, so that first_line() stays inside the line
static_assert(ConfigRegister::MIN_LINE_WORDS_BEFORE_STROBE == 32,
              "update CONFIG_WRITE_WORDS_BEFORE_STROBE in display.py to match");

}  // namespace esphome::epaper_parallel
