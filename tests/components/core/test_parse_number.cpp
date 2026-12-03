#include <gtest/gtest.h>

#include <cstdint>

#include "esphome/core/helpers.h"

namespace esphome::core::testing {

TEST(ParseNumber, UnsignedRejectsNegative) {
  for (const char *str : {"-1", "-0", " -5", "-4294967295", "-18446744073709551615"}) {
    EXPECT_FALSE(parse_number<uint8_t>(str).has_value()) << str;
    EXPECT_FALSE(parse_number<uint32_t>(str).has_value()) << str;
    EXPECT_FALSE(parse_number<uint64_t>(str).has_value()) << str;
  }
}

// strtoul and strtol clamp to the long range on overflow; the clamped value must not be returned.
TEST(ParseNumber, RejectsLongOverflow) {
  EXPECT_FALSE(parse_number<uint64_t>("18446744073709551616").has_value());
  EXPECT_FALSE(parse_number<uint64_t>("99999999999999999999999").has_value());
  EXPECT_FALSE(parse_number<int64_t>("9223372036854775808").has_value());
  EXPECT_FALSE(parse_number<int64_t>("-9223372036854775809").has_value());
  EXPECT_FALSE(parse_number<int32_t>("2147483648").has_value());
  EXPECT_FALSE(parse_number<uint32_t>("4294967296").has_value());
}

TEST(ParseNumber, AcceptsLimits) {
  EXPECT_EQ(parse_number<uint8_t>("255"), uint8_t{255});
  EXPECT_FALSE(parse_number<uint8_t>("256").has_value());
  EXPECT_EQ(parse_number<int8_t>("-128"), int8_t{-128});
  EXPECT_FALSE(parse_number<int8_t>("-129").has_value());
  EXPECT_EQ(parse_number<uint32_t>("4294967295"), UINT32_MAX);
  EXPECT_EQ(parse_number<int32_t>("-2147483648"), INT32_MIN);
  EXPECT_EQ(parse_number<uint32_t>("+7"), 7U);
  EXPECT_EQ(parse_number<uint32_t>(" 42"), 42U);
}

}  // namespace esphome::core::testing
