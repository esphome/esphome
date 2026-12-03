#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <utility>

#include "esphome/core/helpers.h"
#include "esphome/core/string_ref.h"

namespace esphome::core::testing {

// An exact match for StringRef exists, so it wins over the std::string overload's conversion.
static_assert(requires { parse_number<float>(std::declval<const StringRef &>()); });
static_assert(requires { static_cast<optional<float> (*)(const StringRef &)>(&parse_number<float>); });

// Each input must give the same result through StringRef as through std::string.
static constexpr const char *INPUTS[] = {
    "0", "123", "-45", "+7", "255", "256", "-129", "-1234", "4000000000", "12.5", "-0.25", "21.5", "1e3", "2.5e2",
    "1.5E-3", " 42", "", "abc", "12abc", "12 ", "-", ".", "1.2.3", "0x10", "-1x", "1.5kg",
    // 31 characters fit the stack buffer; longer input falls back to a std::string
    "0.00000000000000000000000000001", "00000000000000000000000000000042", "3.14159265358979323846264338327950288"};

template<typename T> static void expect_same_as_string(const char *input) {
  const std::string str(input);
  const auto expected = parse_number<T>(str);
  const auto actual = parse_number<T>(StringRef(str));
  ASSERT_EQ(actual.has_value(), expected.has_value()) << input;
  if (expected.has_value())
    EXPECT_EQ(*actual, *expected) << input;
}

TEST(ParseNumberStringRef, MatchesStdStringOverload) {
  for (const char *input : INPUTS) {
    expect_same_as_string<uint8_t>(input);
    expect_same_as_string<uint32_t>(input);
    expect_same_as_string<int8_t>(input);
    expect_same_as_string<int16_t>(input);
    expect_same_as_string<int32_t>(input);
    expect_same_as_string<float>(input);
  }
}

TEST(ParseNumberStringRef, EmptyHasNoValue) {
  // A default StringRef and one built over the null pointer are both empty.
  EXPECT_FALSE(parse_number<uint32_t>(StringRef()).has_value());
  EXPECT_FALSE(parse_number<int32_t>(StringRef(static_cast<const char *>(nullptr), 0)).has_value());
  EXPECT_FALSE(parse_number<float>(StringRef(static_cast<const char *>(nullptr), 0)).has_value());
}

TEST(ParseNumberStringRef, ViewStopsAtItsLength) {
  // The characters after the view are not part of the number.
  const char buf[] = {'1', '2', '3', '4', '5'};
  EXPECT_EQ(parse_number<uint32_t>(StringRef(buf, 3)), 123U);
  EXPECT_EQ(parse_number<int32_t>(StringRef("-12345", 3)), -12);
  EXPECT_EQ(parse_number<float>(StringRef("1.25junk", 4)), 1.25f);
}

}  // namespace esphome::core::testing
