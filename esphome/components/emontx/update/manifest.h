#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

#include "esphome/components/update/update_entity.h"

namespace esphome::emontx {

/// The firmware release the manifest advertises for the SAMD21.
struct ManifestOffer {
  std::string title;               // "name", empty when absent
  std::string version;             // "version"
  std::string firmware_url;        // builds[chipFamily == "SAMD21"].ota.path
  std::string release_url;         // ota.release_url, empty when absent
  std::string summary;             // ota.summary, empty when absent
  std::array<uint8_t, 32> sha256;  // ota.sha256
};

/// False, leaving `out` untouched, unless `hex` is exactly 64 hexadecimal characters.
bool parse_sha256(const char *hex, size_t len, std::array<uint8_t, 32> &out);

/// False, leaving `offer` untouched, unless a non-empty version, ota.path and a 64 hex character ota.sha256 are
/// present.
bool parse_manifest(const uint8_t *data, size_t len, ManifestOffer &offer);

/// AVAILABLE when `latest` is not empty, `current` is not empty and they differ; else NO_UPDATE.
update::UpdateState offer_state(const std::string &latest, const std::string &current);

}  // namespace esphome::emontx
