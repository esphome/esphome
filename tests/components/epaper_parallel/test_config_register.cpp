#ifdef USE_HOST

#include <gtest/gtest.h>

#include <array>
#include <vector>

#include "esphome/components/epaper_parallel/config_register.h"

namespace esphome::epaper_parallel::testing {

static constexpr uint16_t DATA_BIT = 1 << 10;
static constexpr uint16_t CLOCK_BIT = 1 << 11;
static constexpr uint16_t STROBE_BIT = 1 << 12;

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

static ConfigRegisterEncoder make_encoder() {
  ConfigRegisterEncoder encoder;
  encoder.set_bits(DATA_BIT, CLOCK_BIT, STROBE_BIT);
  return encoder;
}

TEST(EPaperParallelConfigRegister, WriteSetsEveryValue) {
  const auto encoder = make_encoder();
  for (unsigned value = 0; value != 256; value++) {
    std::array<uint16_t, ConfigRegisterEncoder::WRITE_WORDS> words{};
    EXPECT_EQ(encoder.write(words.data(), value), words.data() + words.size());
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
  const auto encoder = make_encoder();
  std::array<uint16_t, ConfigRegisterEncoder::WRITE_WORDS> words{};
  encoder.write(words.data(), 0xA5);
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
  const auto encoder = make_encoder();
  const uint8_t value = CONFIG_POWER_ENABLE | CONFIG_POS_POWER | CONFIG_NEG_POWER | CONFIG_STV | CONFIG_OE;
  for (uint8_t start : {value, static_cast<uint8_t>(value | CONFIG_LE)}) {
    std::array<uint16_t, ConfigRegisterEncoder::LATCH_WORDS> words{};
    EXPECT_EQ(encoder.latch(words.data(), start), words.data() + words.size());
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
  EXPECT_EQ(ConfigRegisterEncoder::LATCH_WORDS % 4, 0u);
}

}  // namespace esphome::epaper_parallel::testing

#endif  // USE_HOST
