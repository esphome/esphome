#include <gtest/gtest.h>

#include <string>
#include <type_traits>

#include "esphome/components/json/json_util.h"
#include "esphome/core/string_ref.h"

namespace esphome::json::testing {

// NOLINTBEGIN(clang-analyzer-cplusplus.NewDeleteLeaks) false positive with ArduinoJson

// StringRef converts to std::string too, so check that each argument type picks one overload
static_assert(std::is_same_v<decltype(parse_json(std::declval<const StringRef &>())), JsonDocument>);
static_assert(std::is_same_v<decltype(parse_json(std::declval<const std::string &>())), JsonDocument>);
static_assert(std::is_same_v<decltype(parse_json("{}")), JsonDocument>);

// A JsonVariant and a braced list convert to both std::string and StringRef; they must still
// pick the std::string overloads, as before the StringRef overloads existed
TEST(JsonParse, JsonVariantAndBracedListUseStdString) {
  JsonDocument outer;
  outer["x"] = R"({"a":1})";
  JsonObject root = outer.as<JsonObject>();
  EXPECT_TRUE(parse_json(root["x"], [](JsonObject inner) { return inner["a"].as<int>() == 1; }));
  EXPECT_EQ(parse_json(root["x"])["a"].as<int>(), 1);

  const char *ptr = R"({"a":1}garbage)";
  EXPECT_TRUE(parse_json({ptr, 7}, [](JsonObject inner) { return inner["a"].as<int>() == 1; }));
  EXPECT_EQ(parse_json({ptr, 7})["a"].as<int>(), 1);

  EXPECT_FALSE(parse_json({}, [](JsonObject) { return true; }));
  EXPECT_TRUE(parse_json({}).isNull());
}

// The parse stops at the StringRef's length; the bytes after it are not valid JSON
TEST(JsonParse, StringRefReadsOnlyItsLength) {
  const char buf[] = R"({"value":42}garbage)";
  const StringRef ref(buf, 12);
  int value = 0;
  EXPECT_TRUE(parse_json(ref, [&value](JsonObject root) {
    value = root["value"];
    return true;
  }));
  EXPECT_EQ(value, 42);

  JsonDocument doc = parse_json(ref);
  EXPECT_EQ(doc["value"].as<int>(), 42);
}

TEST(JsonParse, EmptyStringRefFails) {
  EXPECT_FALSE(parse_json(StringRef(), [](JsonObject) { return true; }));
  EXPECT_TRUE(parse_json(StringRef()).isNull());
}

// std::string and a string literal still go through the std::string overloads
TEST(JsonParse, StdStringAndLiteral) {
  const std::string str = R"({"a":1})";
  EXPECT_TRUE(parse_json(str, [](JsonObject root) { return root["a"].as<int>() == 1; }));
  EXPECT_TRUE(parse_json(R"({"a":1})", [](JsonObject root) { return root["a"].as<int>() == 1; }));
  EXPECT_EQ(parse_json(str)["a"].as<int>(), 1);
}

// NOLINTEND(clang-analyzer-cplusplus.NewDeleteLeaks)

}  // namespace esphome::json::testing
