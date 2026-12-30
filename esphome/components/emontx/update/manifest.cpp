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
  if (firmware_url.empty() || firmware_url.starts_with("http://") || firmware_url.starts_with("https://")) {
    return;
  }
  const char *scheme_end = strstr(source_url, "://");
  const char *host = scheme_end != nullptr ? scheme_end + 3 : source_url;
  // A slash in the query or fragment is not part of the path
  const char *path_end = host + strcspn(host, "?#");
  const char *path = static_cast<const char *>(memchr(host, '/', path_end - host));
  size_t prefix_len;
  if (path == nullptr) {
    // A source without a path: the firmware is at the root of the host
    prefix_len = path_end - source_url;
    if (firmware_url[0] != '/') {
      firmware_url.insert(0, 1, '/');
    }
  } else if (firmware_url[0] == '/') {
    prefix_len = path - source_url;  // scheme and host
  } else {
    const char *dir_end = path_end;
    while (dir_end[-1] != '/') {
      dir_end--;
    }
    prefix_len = dir_end - source_url;  // directory of the manifest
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
