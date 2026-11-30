#include <gtest/gtest.h>

#include <array>
#include <vector>

#include "esphome/core/alloc_helpers.h"
#include "esphome/core/helpers.h"

namespace esphome::testing {

static std::vector<uint8_t> copy_of(const std::vector<uint8_t> &bytes) { return bytes; }

TEST(ByteView, ReadsTheBufferWithoutCopying) {
  const std::array<uint8_t, 4> buffer{1, 2, 3, 4};
  const ByteView view(buffer.data(), 3);
  EXPECT_EQ(view.data(), buffer.data());
  EXPECT_EQ(view.size(), 3U);
  EXPECT_FALSE(view.empty());
  EXPECT_EQ(view[1], 2);
  uint32_t sum = 0;
  for (uint8_t byte : view)
    sum += byte;
  EXPECT_EQ(sum, 6U);
}

TEST(ByteView, ConvertsToVector) {
  const std::array<uint8_t, 3> buffer{1, 2, 3};
  const ByteView view(buffer.data(), buffer.size());
  const std::vector<uint8_t> assigned = view;
  EXPECT_EQ(assigned, (std::vector<uint8_t>{1, 2, 3}));
  EXPECT_EQ(copy_of(view), assigned);
}

TEST(ByteView, ComparesWithVector) {
  const std::array<uint8_t, 3> buffer{1, 2, 3};
  const ByteView view(buffer.data(), buffer.size());
  EXPECT_TRUE(view == (std::vector<uint8_t>{1, 2, 3}));
  EXPECT_FALSE(view == (std::vector<uint8_t>{1, 2}));
  EXPECT_FALSE(view == (std::vector<uint8_t>{1, 2, 4}));
  EXPECT_TRUE(ByteView() == std::vector<uint8_t>{});
}

TEST(ByteView, FormatsAsHex) {
  const std::array<uint8_t, 2> buffer{0xAB, 0x01};
  const ByteView view(buffer.data(), buffer.size());
  char hex[format_hex_size(2)];
  EXPECT_STREQ(format_hex_to(hex, view), "ab01");
  char pretty[format_hex_pretty_size(2)];
  EXPECT_STREQ(format_hex_pretty_to(pretty, view), "AB:01");
  EXPECT_EQ(format_hex(view), "ab01");                      // NOLINT
  EXPECT_EQ(format_hex_pretty(view, ':', false), "AB:01");  // NOLINT
}

// Like CanPayload and RemoteBytes: converts to std::vector and, through std::span, to ByteView
class ConvertibleBytes : public StaticVector<uint8_t, 4> {
 public:
  using StaticVector<uint8_t, 4>::StaticVector;
  operator std::vector<uint8_t>() const { return {this->begin(), this->end()}; }  // NOLINT(google-explicit-constructor)
};

TEST(ByteView, OtherContainersFormatWithoutAmbiguity) {
  ConvertibleBytes bytes;
  bytes.push_back(0xAB);
  bytes.push_back(0x01);
  const std::vector<uint8_t> vec{0xAB, 0x01};
  const std::array<uint8_t, 2> arr{0xAB, 0x01};
  EXPECT_EQ(format_hex(bytes), "ab01");                      // NOLINT
  EXPECT_EQ(format_hex_pretty(bytes, ':', false), "AB:01");  // NOLINT
  EXPECT_EQ(format_hex(vec), "ab01");                        // NOLINT
  EXPECT_EQ(format_hex_pretty(vec, ':', false), "AB:01");    // NOLINT
  EXPECT_EQ(format_hex(arr), "ab01");                        // NOLINT
  char hex[format_hex_size(2)];
  EXPECT_STREQ(format_hex_to(hex, bytes), "ab01");
  EXPECT_STREQ(format_hex_to(hex, vec), "ab01");
  EXPECT_STREQ(format_hex_to(hex, arr), "ab01");
  char pretty[format_hex_pretty_size(2)];
  EXPECT_STREQ(format_hex_pretty_to(pretty, bytes), "AB:01");
  EXPECT_STREQ(format_hex_pretty_to(pretty, vec), "AB:01");
  EXPECT_STREQ(format_hex_pretty_to(pretty, arr), "AB:01");
}

}  // namespace esphome::testing
