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
      const char *path = ota["path"];
      if (path == nullptr || *path == '\0' || !ota["sha256"].is<const char *>()) {
        return false;
      }
      std::array<uint8_t, 32> sha256;
      const char *sha256_hex = ota["sha256"];
      if (!parse_sha256(sha256_hex, strlen(sha256_hex), sha256)) {
        return false;
      }
      offer.title = root["name"] | "";
      offer.version = version;
      offer.firmware_url = path;
      offer.release_url = ota["release_url"] | "";
      offer.summary = ota["summary"] | "";
      offer.sha256 = sha256;
      return true;
    }
    return false;
  });
}

void resolve_firmware_url(const char *source_url, std::string &firmware_url) {
  if (firmware_url.empty() || firmware_url.find("http") != std::string::npos) {
    return;
  }
  const size_t source_len = strlen(source_url);
  size_t prefix_len;
  if (firmware_url[0] == '/') {
    // Scheme and host, up to the first slash after "https://"
    const char *host_end = source_len > 8 ? strchr(source_url + 8, '/') : nullptr;
    prefix_len = host_end != nullptr ? host_end - source_url : source_len;
  } else {
    // Directory of the manifest, up to and including its last slash
    const char *dir_end = strrchr(source_url, '/');
    prefix_len = dir_end != nullptr ? dir_end - source_url + 1 : 0;
  }
  firmware_url.insert(0, source_url, prefix_len);
}

namespace {

struct Version {
  uint32_t numbers[3]{};  // major, minor, patch
  bool pre_release{false};
};

// "v1.2.1", "1.2" and "v1.2.1-rc1" parse; anything after the numbers marks a pre-release
bool parse_version(const std::string &text, Version &version) {
  const char *ptr = text.c_str();
  if (*ptr == 'v' || *ptr == 'V') {
    ptr++;
  }
  for (size_t i = 0; i < 3; i++) {
    if (*ptr < '0' || *ptr > '9') {
      return false;
    }
    while (*ptr >= '0' && *ptr <= '9') {
      version.numbers[i] = version.numbers[i] * 10 + (*ptr++ - '0');
    }
    if (*ptr != '.') {
      if (i == 0) {
        return false;
      }
      break;
    }
    if (i < 2) {
      ptr++;
    }
  }
  version.pre_release = *ptr != '\0';
  return true;
}

}  // namespace

update::UpdateState offer_state(const std::string &latest, const std::string &current) {
  if (latest.empty() || current.empty() || latest == current) {
    return update::UPDATE_STATE_NO_UPDATE;
  }
  Version latest_version, current_version;
  if (!parse_version(latest, latest_version) || !parse_version(current, current_version)) {
    return update::UPDATE_STATE_AVAILABLE;
  }
  for (size_t i = 0; i < 3; i++) {
    if (latest_version.numbers[i] != current_version.numbers[i]) {
      return latest_version.numbers[i] > current_version.numbers[i] ? update::UPDATE_STATE_AVAILABLE
                                                                    : update::UPDATE_STATE_NO_UPDATE;
    }
  }
  // Same numbers: only a release replaces a pre-release
  return current_version.pre_release && !latest_version.pre_release ? update::UPDATE_STATE_AVAILABLE
                                                                    : update::UPDATE_STATE_NO_UPDATE;
}

}  // namespace esphome::emontx
