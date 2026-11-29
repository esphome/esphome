#include <gtest/gtest.h>

#include <string>

#include "esphome/components/json/json_util.h"
#include "esphome/core/log.h"

namespace esphome::json::testing {

// NOLINTBEGIN(clang-analyzer-cplusplus.NewDeleteLeaks) false positive with ArduinoJson
// A LogString goes into the document by pointer, not as a copy, and serializes as its text
TEST(JsonLinked, LogStringIsLinked) {
  const LogString *state = LOG_STR("heat_cool");
  JsonDocument doc;
  doc["mode"] = linked(state);
  doc["modes"].to<JsonArray>().add(linked(state));
  EXPECT_EQ(doc["mode"].as<const char *>(), LOG_STR_ARG(state));
  EXPECT_EQ(doc["modes"][0].as<const char *>(), LOG_STR_ARG(state));
  std::string out;
  serializeJson(doc, out);
  EXPECT_EQ(out, R"({"mode":"heat_cool","modes":["heat_cool"]})");
}
// NOLINTEND(clang-analyzer-cplusplus.NewDeleteLeaks)

}  // namespace esphome::json::testing
