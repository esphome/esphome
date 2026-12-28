#include <gtest/gtest.h>

#include "esphome/components/audio/audio.h"
#include "esphome/components/sendspin/media_source/buffer_check.h"

namespace esphome::sendspin_::testing {

// min_buffer_ms is 500, as the media source configures it.
static constexpr uint32_t MIN_BUFFER_MS = 500;

struct BufferCase {
  const char *name;
  uint32_t sample_rate;
  uint8_t bit_depth;
  uint8_t channels;
  uint32_t buffer_size;
  bool too_small;
};

static constexpr BufferCase BUFFER_CASES[] = {
    // 576000 bytes needed, but only 400000 of 600000 are advertised
    {"Size600000At192k24Bit", 192000, 24, 2, 600000, true},
    {"DefaultSizeAt192k24Bit", 192000, 24, 2, 1000000, false},
    {"DefaultSizeAt48k16Bit", 48000, 16, 2, 1000000, false},
};

class BufferCheckTest : public ::testing::TestWithParam<BufferCase> {};

TEST_P(BufferCheckTest, ComparesAgainstAdvertisedShare) {
  const BufferCase &c = GetParam();
  const uint32_t needed = audio::AudioStreamInfo(c.bit_depth, c.channels, c.sample_rate).ms_to_bytes(MIN_BUFFER_MS);

  EXPECT_EQ(needed > advertised_buffer_bytes(c.buffer_size), c.too_small);
  // The suggested size is the smallest one whose advertised share holds the audio
  EXPECT_GE(advertised_buffer_bytes(buffer_size_for(needed)), needed);
  EXPECT_LT(advertised_buffer_bytes(buffer_size_for(needed) - 1), needed);
}

INSTANTIATE_TEST_SUITE_P(Sendspin, BufferCheckTest, ::testing::ValuesIn(BUFFER_CASES),
                         [](const ::testing::TestParamInfo<BufferCase> &info) { return info.param.name; });

}  // namespace esphome::sendspin_::testing
