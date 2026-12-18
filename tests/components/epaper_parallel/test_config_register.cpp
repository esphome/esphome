#ifdef USE_HOST

#include <gtest/gtest.h>

#include <array>
#include <vector>

#include "esphome/components/epaper_parallel/config_register.h"

namespace esphome::epaper_parallel::testing {

static constexpr uint16_t DATA_BIT = ConfigRegister::DATA_BIT;
static constexpr uint16_t CLOCK_BIT = ConfigRegister::CLOCK_BIT;
static constexpr uint16_t STROBE_BIT = ConfigRegister::STROBE_BIT;
static constexpr uint16_t SPH_BIT = 1 << 9;
static constexpr uint16_t CKV_BIT = 1 << 8;

// A 74HC4094: the data input shifts into QP0 on a rising clock, and the outputs follow the shift register while the
// strobe is high
struct Register4094 {
  uint8_t shift{0};
  uint8_t outputs{0};
  bool clock{false};
  // Every value the outputs took, in order
  std::vector<uint8_t> history;

  void apply(uint16_t word) {
    const bool clock_now = word & CLOCK_BIT;
    if (clock_now && !this->clock)
      this->shift = (this->shift << 1) | ((word & DATA_BIT) ? 1 : 0);
    this->clock = clock_now;
    if ((word & STROBE_BIT) && this->outputs != this->shift) {
      this->outputs = this->shift;
      this->history.push_back(this->outputs);
    }
  }
};

TEST(EPaperParallelConfigRegister, WriteSetsEveryValue) {
  for (unsigned value = 0; value != 256; value++) {
    std::array<uint16_t, ConfigRegister::WRITE_WORDS> words{};
    EXPECT_EQ(ConfigRegister::write(words.data(), value), words.data() + words.size());
    Register4094 reg;
    // Start from a different value, so each write must change the outputs
    reg.shift = reg.outputs = ~value;
    for (uint16_t word : words)
      reg.apply(word);
    EXPECT_EQ(reg.outputs, value);
    // The outputs change only once, when the whole value is in the register
    EXPECT_EQ(reg.history.size(), 1u);
  }
}

TEST(EPaperParallelConfigRegister, WriteKeepsClockAndStrobeApart) {
  std::array<uint16_t, ConfigRegister::WRITE_WORDS> words{};
  ConfigRegister::write(words.data(), 0xA5);
  uint16_t previous = 0;
  for (uint16_t word : words) {
    // Only the register inputs are driven
    EXPECT_EQ(word & ~(DATA_BIT | CLOCK_BIT | STROBE_BIT), 0);
    EXPECT_FALSE((word & CLOCK_BIT) && (word & STROBE_BIT));
    // The data is set up before the clock rises
    if ((word & CLOCK_BIT) && !(previous & CLOCK_BIT))
      EXPECT_EQ(word & DATA_BIT, previous & DATA_BIT);
    previous = word;
  }
  // The strobe goes low again with the next word that does not set it, so a write ends with it high
  EXPECT_TRUE(words.back() & STROBE_BIT);
}

TEST(EPaperParallelConfigRegister, LatchPulsesLeOnly) {
  const uint8_t value = CONFIG_POWER_ENABLE | CONFIG_POS_POWER | CONFIG_NEG_POWER | CONFIG_STV | CONFIG_OE;
  for (uint8_t start : {value, static_cast<uint8_t>(value | CONFIG_LE)}) {
    std::array<uint16_t, ConfigRegister::LATCH_WORDS> words{};
    EXPECT_EQ(ConfigRegister::latch(words.data(), start), words.data() + words.size());
    Register4094 reg;
    reg.shift = reg.outputs = value;
    for (uint16_t word : words)
      reg.apply(word);
    ASSERT_EQ(reg.history.size(), 2u);
    EXPECT_EQ(reg.history[0], value | CONFIG_LE);
    EXPECT_EQ(reg.history[1], value);
  }
}

TEST(EPaperParallelConfigRegister, LatchWordsFitTheBounceBufferCopy) {
  // The bounce buffer callback copies the line prefix 32 bits at a time, and the pixel words 4 at a time
  EXPECT_EQ(ConfigRegister::LATCH_WORDS % 4, 0u);
}

// The first line starts the gate scan: STV active as CKV rises, and inactive again before CKV falls
TEST(EPaperParallelConfigRegister, FirstLineEndsStvInsideTheCkvPulse) {
  const uint8_t value =
      CONFIG_POWER_ENABLE | CONFIG_POS_POWER | CONFIG_NEG_POWER | CONFIG_STV | CONFIG_MODE | CONFIG_OE;
  // The smallest line the configuration allows for each pulse length, and the panel's own line
  for (size_t ckv_high : {4u, 60u, 120u, 236u}) {
    for (size_t line_words : {ckv_high / 2 + ConfigRegister::MIN_LINE_WORDS_BEFORE_STROBE, size_t{240}}) {
      if (line_words < ckv_high + 4)
        continue;
      SCOPED_TRACE(::testing::Message() << "ckv_high " << ckv_high << ", line_words " << line_words);
      std::vector<uint16_t> words(ConfigRegister::LATCH_WORDS + line_words);
      EXPECT_EQ(ConfigRegister::first_line(words.data(), line_words, ckv_high, value, SPH_BIT, CKV_BIT),
                words.data() + words.size());
      Register4094 reg;
      reg.shift = reg.outputs = value;
      bool ckv = false;
      int rises = 0;
      for (size_t i = 0; i != words.size(); i++) {
        const uint16_t word = words[i];
        reg.apply(word);
        const bool ckv_now = word & CKV_BIT;
        if (ckv_now && !ckv) {
          rises++;
          // STV is active low
          EXPECT_EQ(reg.outputs & CONFIG_STV, 0);
          EXPECT_EQ(i, ConfigRegister::LATCH_WORDS + line_words - ckv_high);
        }
        ckv = ckv_now;
        // The pixel words carry SPH and no pixels
        if (i >= ConfigRegister::LATCH_WORDS)
          EXPECT_EQ(word & (SPH_BIT | 0xFF), SPH_BIT);
      }
      EXPECT_EQ(rises, 1);
      // CKV is still high at the end of the line, and STV is inactive by then
      EXPECT_TRUE(ckv);
      EXPECT_EQ(reg.outputs, value);
      // LE pulsed once, at the start, with STV active; then STV ended
      ASSERT_EQ(reg.history.size(), 3u);
      EXPECT_EQ(reg.history[0], (value & ~CONFIG_STV) | CONFIG_LE);
      EXPECT_EQ(reg.history[1], value & ~CONFIG_STV);
      EXPECT_EQ(reg.history[2], value);
    }
  }
}

}  // namespace esphome::epaper_parallel::testing

#endif  // USE_HOST
