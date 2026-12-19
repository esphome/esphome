#include <gtest/gtest.h>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>
#include <vector>

// External components define short macros (wmbus_common's CHECK is a statement), and main.cpp includes their
// headers before this one, so its template parameter names must not be all-caps words like these.
// NOLINTBEGIN(cppcoreguidelines-macro-usage)
#define CHECK(n) \
  if (!(n)) \
    return false;
#define WARN(n) static_assert(false, "WARN macro expanded")
#define MAX "MAX macro expanded"  // object-like, as the old MAX template parameter was never called
// NOLINTEND(cppcoreguidelines-macro-usage)
#include "esphome/core/frame_reader.h"
#undef CHECK
#undef WARN
#undef MAX

namespace esphome::core::testing {

namespace {

bool second_byte_not_ff(const uint8_t *buf) { return buf[1] != 0xFF; }

size_t warned_len = 0;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
void note_too_long(size_t len) { warned_len = len; }

// A5, one byte at 1 holds the whole length, with both options that take a function
using Checked = FrameFormat<FrameHeader<0xA5>, FrameLengthU8<LengthField{.offset = 1}>,
                            CheckFirstBytes<2, second_byte_not_ff>, WarnIfLongerThan<8, note_too_long>>;

}  // namespace

TEST(FrameReaderMacroTest, OptionsWorkWithShortMacrosDefined) {
  LengthFrameReader<16, Checked> reader;
  std::vector<size_t> frames;
  auto handle = [&](const uint8_t * /*frame*/, size_t len) {
    frames.push_back(len);
    return true;
  };
  warned_len = 0;
  for (uint8_t c : {0xA5, 0x03, 0x00, 0xA5, 0x0A, 0, 0, 0, 0, 0, 0, 0, 0})
    reader.feed(c, handle);

  ASSERT_EQ(frames.size(), 1U);
  EXPECT_EQ(frames[0], 3U);
  EXPECT_EQ(warned_len, 10U);
}

}  // namespace esphome::core::testing
