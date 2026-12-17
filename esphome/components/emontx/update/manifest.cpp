#include "manifest.h"

#include "esphome/components/json/json_util.h"
#include "esphome/core/helpers.h"

namespace esphome::emontx {

bool parse_manifest(const uint8_t *data, size_t len, ManifestOffer &offer) {
  return json::parse_json(data, len, [&offer](JsonObject root) -> bool {
    if (!root["version"].is<const char *>() || !root["builds"].is<JsonArray>()) {
      return false;
    }
    JsonArray builds = root["builds"];
    for (JsonObject build : builds) {
      if (build["chipFamily"].as<std::string>() != "SAMD21") {
        continue;
      }
      JsonObject ota = build["ota"];
      if (!ota["path"].is<const char *>() || !ota["sha256"].is<const char *>()) {
        return false;
      }
      std::array<uint8_t, 32> sha256;
      const std::string sha256_hex = ota["sha256"].as<std::string>();
      if (sha256_hex.size() != 2 * sha256.size() || !parse_hex(sha256_hex, sha256.data(), sha256.size())) {
        return false;
      }
      offer.title = root["name"] | "";
      offer.version = root["version"].as<std::string>();
      offer.firmware_url = ota["path"].as<std::string>();
      offer.release_url = ota["release_url"] | "";
      offer.summary = ota["summary"] | "";
      offer.sha256 = sha256;
      return true;
    }
    return false;
  });
}

update::UpdateState offer_state(const std::string &latest, const std::string &current) {
  return !latest.empty() && !current.empty() && latest != current ? update::UPDATE_STATE_AVAILABLE
                                                                  : update::UPDATE_STATE_NO_UPDATE;
}

}  // namespace esphome::emontx
