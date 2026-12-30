#include <gtest/gtest.h>

#include "esphome/components/json/json_util.h"
#include "esphome/core/helpers.h"

// The MQTT transport is not available on the host, but the discovery JSON builder is platform-independent.
#define USE_MQTT
#include "esphome/components/mqtt/mqtt_discovery.h"
#undef USE_MQTT

namespace esphome::mqtt::testing {

// NOLINTBEGIN(clang-analyzer-cplusplus.NewDeleteLeaks) false positive with ArduinoJson
TEST(MQTTDiscoveryEntityID, DeviceNameUsesDefaultEntityId) {
  const auto payload = json::build_json(
      [](JsonObject root) { add_default_entity_id<128>(root, true, "switch", "boiler", "temperature"); });
  EXPECT_EQ(std::string(payload), R"({"default_entity_id":"switch.boiler_temperature"})");
}

// NOLINTEND(clang-analyzer-cplusplus.NewDeleteLeaks)

TEST(MQTTDiscoveryEntityID, NoObjectIdGeneratorOmitsDefaultEntityId) {
  const auto payload = json::build_json(
      [](JsonObject root) { add_default_entity_id<128>(root, false, "sensor", "boiler", "temperature"); });
  EXPECT_EQ(std::string(payload), R"({})");
}

}  // namespace esphome::mqtt::testing
