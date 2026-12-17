#include "manifest.h"

#include <cstring>

#include "esphome/components/json/json_util.h"
#include "esphome/core/helpers.h"

namespace esphome::emontx {

bool parse_sha256(const char *hex, size_t len, std::array<uint8_t, 32> &out) {
  std::array<uint8_t, 32> parsed;
  if (len != 2 * parsed.size() || parse_hex(hex, len, parsed.data(), parsed.size()) != len) {
    return false;
  }
  out = parsed;
  return true;
}

bool parse_manifest(const uint8_t *data, size_t len, ManifestOffer &offer) {
  return json::parse_json(data, len, [&offer](JsonObject root) -> bool {
    const char *version = root["version"];
    if (version == nullptr || *version == '\0' || !root["builds"].is<JsonArray>()) {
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
      const char *sha256_hex = ota["sha256"];
      if (!parse_sha256(sha256_hex, strlen(sha256_hex), sha256)) {
        return false;
      }
      offer.title = root["name"] | "";
      offer.version = version;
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
