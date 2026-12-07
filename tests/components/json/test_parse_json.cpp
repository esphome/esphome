#include <gtest/gtest.h>

#include <cstdint>
#include <string>

#include "esphome/components/json/json_util.h"

using esphome::json::json_parse_t;
using esphome::json::parse_json;

namespace {

// NOLINTBEGIN(clang-analyzer-cplusplus.NewDeleteLeaks) false positive with ArduinoJson
bool read_ok(JsonObject root) { return root["ok"].as<bool>(); }

// 16 bytes of captures on 32-bit, past what std::function keeps inline
TEST(ParseJson, LargeCaptureLambdaMatchesStdFunction) {
  uint32_t a = 0, b = 0, c = 0;
  const char *seen = nullptr;
  auto read = [&a, &b, &c, &seen](JsonObject root) {
    a = root["a"];
    b = root["b"];
    c = root["c"];
    seen = "yes";
    return true;
  };
  static_assert(sizeof(read) > 8);
  const std::string data = R"({"a":1,"b":2,"c":3})";
  EXPECT_TRUE(parse_json(data, read));
  EXPECT_EQ(a + b + c, 6u);
  EXPECT_STREQ(seen, "yes");
  const json_parse_t as_function = read;
  a = b = c = 0;
  EXPECT_TRUE(parse_json(data, as_function));
  EXPECT_EQ(a + b + c, 6u);
}

TEST(ParseJson, CallableKindsAllParse) {
  const std::string data = R"({"ok":true})";
  const auto *bytes = reinterpret_cast<const uint8_t *>(data.data());
  EXPECT_TRUE(parse_json(data, read_ok));
  EXPECT_TRUE(parse_json(bytes, data.size(), &read_ok));
  EXPECT_TRUE(parse_json(bytes, data.size(), [](JsonObject root) { return root["ok"].as<bool>(); }));
  int calls = 0;
  auto counting = [&calls](JsonObject root) mutable {
    calls++;
    return root["ok"].as<bool>();
  };
  EXPECT_TRUE(parse_json(data, counting));
  EXPECT_EQ(calls, 1);
}

TEST(ParseJson, CallbackResultAndInvalidInput) {
  bool called = false;
  auto reject = [&called](JsonObject) {
    called = true;
    return false;
  };
  EXPECT_FALSE(parse_json(std::string(R"({"x":1})"), reject));
  EXPECT_TRUE(called);
  called = false;
  EXPECT_FALSE(parse_json(std::string("not json"), reject));
  EXPECT_FALSE(called);
}
// NOLINTEND(clang-analyzer-cplusplus.NewDeleteLeaks)

}  // namespace
