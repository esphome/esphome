#ifdef USE_HOST

#include <gtest/gtest.h>

#include <array>
#include <cstring>

#include "esphome/components/epaper_parallel/frame_encoder.h"

namespace esphome::epaper_parallel::testing {

static constexpr size_t PIXELS = 16;
static constexpr size_t WORDS = PIXELS / 8;
static constexpr size_t PHASES = 2;

// A different command for most (to, from, phase) combinations, including 0 (no drive) and 3
static uint8_t expected_code(uint8_t to, uint8_t from, uint8_t phase) { return (to * 3 + from + phase) & 0x03; }

static std::array<uint8_t, PHASE_BYTES * PHASES> make_waveform() {
  std::array<uint8_t, PHASE_BYTES * PHASES> table{};
  for (uint8_t phase = 0; phase != PHASES; phase++) {
    for (uint8_t to = 0; to != 16; to++) {
      for (uint8_t from = 0; from != 16; from++)
        table[PHASE_BYTES * phase + to * 4 + from / 4] |= expected_code(to, from, phase) << (6 - 2 * (from % 4));
    }
  }
  return table;
}

static const std::array<uint8_t, PHASE_BYTES * PHASES> WAVEFORM = make_waveform();

// One image row in canvas order: two pixels per byte, the left one in the low nibble
static std::array<uint32_t, WORDS> make_row(const std::array<uint8_t, PIXELS> &levels) {
  std::array<uint8_t, PIXELS / 2> bytes{};
  for (size_t i = 0; i != PIXELS; i++)
    bytes[i / 2] |= levels[i] << (4 * (i & 1));
  std::array<uint32_t, WORDS> words{};
  memcpy(words.data(), bytes.data(), bytes.size());
  return words;
}

// Mixed levels, and some pixels equal to OLD
static constexpr std::array<uint8_t, PIXELS> NEW{0, 15, 7, 3, 12, 1, 9, 9, 4, 15, 0, 6, 11, 2, 13, 8};
static constexpr std::array<uint8_t, PIXELS> OLD{0, 3, 7, 14, 12, 5, 2, 9, 4, 0, 15, 6, 1, 2, 10, 8};
static constexpr std::array<uint8_t, PIXELS> WHITE{15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15};

class FrameEncoderTest : public ::testing::Test {
 protected:
  FrameEncoder encoder_;
  std::array<uint8_t, PIXELS / 4> out_{};

  void encode_(const std::array<uint8_t, PIXELS> &levels, const std::array<uint8_t, PIXELS> *old) {
    const auto cur = make_row(levels);
    const auto prev = old == nullptr ? std::array<uint32_t, WORDS>{} : make_row(*old);
    this->encoder_.encode_row(this->out_.data(), cur.data(), old == nullptr ? nullptr : prev.data(), WORDS);
  }

  // The command for pixel x: 4 pixels to a byte, the leftmost in the top bits
  uint8_t command_at_(size_t x) const { return (this->out_[x / 4] >> (6 - 2 * (x % 4))) & 0x03; }
};

TEST_F(FrameEncoderTest, ConstantPassesRepeatTheCommand) {
  this->encoder_.load({nullptr, 8, COMMAND_DARKEN, false}, 0);
  EXPECT_EQ(this->encoder_.constant(), 0x55555555u);
  this->encoder_.load({nullptr, 8, COMMAND_LIGHTEN, false}, 0);
  EXPECT_EQ(this->encoder_.constant(), 0xAAAAAAAAu);
}

TEST_F(FrameEncoderTest, WaveformLooksUpNewAndOldLevels) {
  for (uint8_t phase = 0; phase != PHASES; phase++) {
    this->encoder_.load({WAVEFORM.data(), PHASES, 0, false}, phase);
    EXPECT_EQ(this->encoder_.constant(), 0u);
    this->encode_(NEW, &OLD);
    for (size_t x = 0; x != PIXELS; x++)
      EXPECT_EQ(this->command_at_(x), expected_code(NEW[x], OLD[x], phase)) << "phase " << +phase << " pixel " << x;
  }
}

TEST_F(FrameEncoderTest, WhiteOldImageMatchesAnAllWhiteRow) {
  this->encoder_.load({WAVEFORM.data(), PHASES, 0, false}, 1);
  this->encode_(NEW, nullptr);
  const auto from_null = this->out_;
  this->encode_(NEW, &WHITE);
  EXPECT_EQ(from_null, this->out_);
  for (size_t x = 0; x != PIXELS; x++)
    EXPECT_EQ(this->command_at_(x), expected_code(NEW[x], 15, 1)) << "pixel " << x;
}

TEST_F(FrameEncoderTest, ChangedOnlyWaveformStartsFromWhite) {
  this->encoder_.load({WAVEFORM.data(), PHASES, 0, true}, 1);
  EXPECT_EQ(this->encoder_.constant(), 0u);
  this->encode_(NEW, &OLD);
  for (size_t x = 0; x != PIXELS; x++) {
    const uint8_t expected = NEW[x] == OLD[x] ? 0 : expected_code(NEW[x], 15, 1);
    EXPECT_EQ(this->command_at_(x), expected) << "pixel " << x;
  }
}

TEST_F(FrameEncoderTest, ChangedOnlyCommandSkipsUnchangedPixels) {
  this->encoder_.load({nullptr, 4, COMMAND_LIGHTEN, true}, 0);
  EXPECT_EQ(this->encoder_.constant(), 0u);
  this->encode_(NEW, &OLD);
  for (size_t x = 0; x != PIXELS; x++)
    EXPECT_EQ(this->command_at_(x), NEW[x] == OLD[x] ? 0 : COMMAND_LIGHTEN) << "pixel " << x;
}

}  // namespace esphome::epaper_parallel::testing

#endif  // USE_HOST
