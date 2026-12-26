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

/// Makes a relative `firmware_url` absolute, as the http_request update platform does: one starting with '/' is
/// put after the scheme and host of `source_url`, any other one in the directory of the manifest.
void resolve_firmware_url(const char *source_url, std::string &firmware_url);

/// AVAILABLE when both are known and `latest` is the newer one, as Home Assistant orders them: by major, minor
/// and patch number, and at equal numbers a release is newer than a pre-release ("v1.2.1" over "v1.2.1-rc1").
/// A version that does not start with two numbers can't be ordered: then AVAILABLE when the two differ.
update::UpdateState offer_state(const std::string &latest, const std::string &current);

}  // namespace esphome::emontx
