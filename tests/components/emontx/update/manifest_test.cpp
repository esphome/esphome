#include <gtest/gtest.h>

#include <array>
#include <string>

#include "esphome/components/emontx/update/manifest.h"

namespace esphome::emontx::testing {

namespace {
const char *const VALID =
    R"({"name":"emon32 firmware","version":"v1.2.0","builds":[{"chipFamily":"SAMD21","ota":{)"
    R"("path":"https://github.com/openenergymonitor/emon32-fw/releases/download/v1.2.0/emon32-v1.2.0-062c777.bin",)"
    R"("md5":"2d6af646f40c101da5983f60aa22d247",)"
    R"("sha256":"638645862096fecf6817738cbb0c694559fcc2506a833845a7a1921c267c7206",)"
    R"("size":62616,)"
    R"("release_url":"https://github.com/openenergymonitor/emon32-fw/releases/tag/v1.2.0"}}]})";

const char *const NO_SHA256 =
    R"({"name":"emon32 firmware","version":"v1.2.0","builds":[{"chipFamily":"SAMD21","ota":{)"
    R"("path":"https://github.com/openenergymonitor/emon32-fw/releases/download/v1.2.0/emon32-v1.2.0-062c777.bin",)"
    R"("md5":"2d6af646f40c101da5983f60aa22d247",)"
    R"("size":62616,)"
    R"("release_url":"https://github.com/openenergymonitor/emon32-fw/releases/tag/v1.2.0"}}]})";

const char *const NO_VERSION =
    R"({"name":"emon32 firmware","builds":[{"chipFamily":"SAMD21","ota":{)"
    R"("path":"https://github.com/openenergymonitor/emon32-fw/releases/download/v1.2.0/emon32-v1.2.0-062c777.bin",)"
    R"("md5":"2d6af646f40c101da5983f60aa22d247",)"
    R"("sha256":"638645862096fecf6817738cbb0c694559fcc2506a833845a7a1921c267c7206",)"
    R"("size":62616,)"
    R"("release_url":"https://github.com/openenergymonitor/emon32-fw/releases/tag/v1.2.0"}}]})";

bool parse(const std::string &json, ManifestOffer &offer) {
  return parse_manifest(reinterpret_cast<const uint8_t *>(json.data()), json.size(), offer);
}

std::string replaced(std::string text, const std::string &from, const std::string &to) {
  text.replace(text.find(from), from.size(), to);
  return text;
}
}  // namespace

TEST(EmonTxManifest, ValidManifest) {
  ManifestOffer offer;
  ASSERT_TRUE(parse(VALID, offer));
  EXPECT_EQ(offer.title, "emon32 firmware");
  EXPECT_EQ(offer.version, "v1.2.0");
  EXPECT_EQ(offer.firmware_url,
            "https://github.com/openenergymonitor/emon32-fw/releases/download/v1.2.0/emon32-v1.2.0-062c777.bin");
  EXPECT_EQ(offer.release_url, "https://github.com/openenergymonitor/emon32-fw/releases/tag/v1.2.0");
  EXPECT_EQ(offer.sha256[0], 0x63);
  EXPECT_EQ(offer.sha256[31], 0x06);
}

TEST(EmonTxManifest, RejectedManifestLeavesOfferUntouched) {
  ManifestOffer offer;
  offer.version = "v1.1.1";
  EXPECT_FALSE(parse("<html>Sign in to the network</html>", offer));          // not JSON
  EXPECT_FALSE(parse(std::string(VALID).substr(0, 200), offer));              // cut short
  EXPECT_FALSE(parse(NO_SHA256, offer));                                      // no checksum
  EXPECT_FALSE(parse(replaced(VALID, "SAMD21", "ESP32"), offer));             // no SAMD21 build
  EXPECT_FALSE(parse(replaced(VALID, "638645", "63864z"), offer));            // bad hex
  EXPECT_FALSE(parse(replaced(VALID, R"(7c7206")", R"(7c720600")"), offer));  // checksum too long
  EXPECT_FALSE(parse(NO_VERSION, offer));
  EXPECT_FALSE(parse(replaced(VALID, R"("version":"v1.2.0")", R"("version":"")"), offer));  // empty version
  EXPECT_FALSE(parse(replaced(VALID, R"("path":)", R"("paths":)"), offer));                 // no ota.path
  EXPECT_FALSE(parse(
      replaced(
          VALID,
          R"("path":"https://github.com/openenergymonitor/emon32-fw/releases/download/v1.2.0/emon32-v1.2.0-062c777.bin")",
          R"("path":"")"),
      offer));                                                                                 // empty ota.path
  EXPECT_FALSE(parse(R"({"name":"emon32 firmware","version":"v1.2.0","builds":[]})", offer));  // no builds
  EXPECT_EQ(offer.version, "v1.1.1");
}

TEST(EmonTxManifest, Samd21BuildIsUsedAfterAnotherChip) {
  const std::string esp32_first =
      replaced(VALID, "[{",
               R"([{"chipFamily":"ESP32","ota":{"path":"https://example.com/esp32.bin","sha256":")"
               R"(0000000000000000000000000000000000000000000000000000000000000000"}},{)");
  ManifestOffer offer;
  ASSERT_TRUE(parse(esp32_first, offer));
  EXPECT_EQ(offer.firmware_url,
            "https://github.com/openenergymonitor/emon32-fw/releases/download/v1.2.0/emon32-v1.2.0-062c777.bin");
  EXPECT_EQ(offer.sha256[0], 0x63);
}

TEST(EmonTxManifest, NameAbsentAndSummaryPresent) {
  std::string manifest = replaced(VALID, R"("name":"emon32 firmware",)", "");
  manifest = replaced(manifest, R"("size":62616,)", R"("size":62616,"summary":"Fixes the pulse count",)");
  ManifestOffer offer;
  ASSERT_TRUE(parse(manifest, offer));
  EXPECT_EQ(offer.title, "");
  EXPECT_EQ(offer.summary, "Fixes the pulse count");
}

TEST(EmonTxManifest, ParseSha256) {
  const std::string valid = "638645862096fecf6817738cbb0c694559fcc2506a833845a7a1921c267c7206";
  std::array<uint8_t, 32> out;
  ASSERT_TRUE(parse_sha256(valid.data(), valid.size(), out));
  EXPECT_EQ(out[0], 0x63);
  EXPECT_EQ(out[31], 0x06);

  std::array<uint8_t, 32> untouched;
  untouched.fill(0xAA);
  out = untouched;
  const std::string short_hex = valid.substr(0, 62);
  const std::string long_hex = valid + "00";
  const std::string bad_hex = replaced(valid, "638645", "63864z");
  EXPECT_FALSE(parse_sha256(short_hex.data(), short_hex.size(), out));
  EXPECT_FALSE(parse_sha256(long_hex.data(), long_hex.size(), out));
  EXPECT_FALSE(parse_sha256(bad_hex.data(), bad_hex.size(), out));
  EXPECT_FALSE(parse_sha256("", 0, out));
  EXPECT_EQ(out, untouched);
}

TEST(EmonTxManifest, ResolveFirmwareUrl) {
  const char *source = "https://example.com/fw/latest/manifest.json";
  std::string url = "https://other.example.com/fw.bin";
  resolve_firmware_url(source, url);
  EXPECT_EQ(url, "https://other.example.com/fw.bin");  // absolute: unchanged

  url = "emon32.bin";
  resolve_firmware_url(source, url);
  EXPECT_EQ(url, "https://example.com/fw/latest/emon32.bin");  // next to the manifest

  url = "/releases/emon32.bin";
  resolve_firmware_url(source, url);
  EXPECT_EQ(url, "https://example.com/releases/emon32.bin");  // from the root of the host

  url = "/http/emon32-http-fix.bin";
  resolve_firmware_url(source, url);
  EXPECT_EQ(url, "https://example.com/http/emon32-http-fix.bin");  // "http" in a relative path

  url = "emon32.bin";
  resolve_firmware_url("https://example.com", url);
  EXPECT_EQ(url, "https://example.com/emon32.bin");  // source without a path
}

TEST(EmonTxManifest, ResolveFirmwareUrlIgnoresQueryAndFragment) {
  std::string url = "emon32.bin";
  resolve_firmware_url("https://example.com/fw/manifest.json?token=a/b", url);
  EXPECT_EQ(url, "https://example.com/fw/emon32.bin");

  url = "emon32.bin";
  resolve_firmware_url("https://example.com/fw/manifest.json#a/b", url);
  EXPECT_EQ(url, "https://example.com/fw/emon32.bin");

  url = "emon32.bin";
  resolve_firmware_url("https://example.com?token=a/b", url);
  EXPECT_EQ(url, "https://example.com/emon32.bin");

  url = "/releases/emon32.bin";
  resolve_firmware_url("https://example.com?token=a/b", url);
  EXPECT_EQ(url, "https://example.com/releases/emon32.bin");
}

TEST(EmonTxManifest, OfferState) {
  EXPECT_EQ(offer_state("v1.2.0", "v1.1.1"), update::UPDATE_STATE_AVAILABLE);
  EXPECT_EQ(offer_state("v1.2.0", "v1.2.0"), update::UPDATE_STATE_NO_UPDATE);
  EXPECT_EQ(offer_state("v1.2.0", ""), update::UPDATE_STATE_NO_UPDATE);
  EXPECT_EQ(offer_state("", "v1.2.0"), update::UPDATE_STATE_NO_UPDATE);
}

TEST(EmonTxManifest, OfferStateOnlyForANewerVersion) {
  EXPECT_EQ(offer_state("v1.1.1", "v1.2.0"), update::UPDATE_STATE_NO_UPDATE);
  EXPECT_EQ(offer_state("v1.10.0", "v1.9.3"), update::UPDATE_STATE_AVAILABLE);
  EXPECT_EQ(offer_state("v1.9.3", "v1.10.0"), update::UPDATE_STATE_NO_UPDATE);
  EXPECT_EQ(offer_state("v2.0.0", "v1.99.99"), update::UPDATE_STATE_AVAILABLE);
  EXPECT_EQ(offer_state("1.2.1", "v1.2.0"), update::UPDATE_STATE_AVAILABLE);
  EXPECT_EQ(offer_state("v1.2", "v1.2.0"), update::UPDATE_STATE_NO_UPDATE);
}

TEST(EmonTxManifest, OfferStateReleaseReplacesPreRelease) {
  EXPECT_EQ(offer_state("v1.2.1", "v1.2.1-test"), update::UPDATE_STATE_AVAILABLE);
  EXPECT_EQ(offer_state("v1.2.1-test", "v1.2.1"), update::UPDATE_STATE_NO_UPDATE);
  EXPECT_EQ(offer_state("v1.2.0-manifest-test", "v1.2.0"), update::UPDATE_STATE_NO_UPDATE);
  EXPECT_EQ(offer_state("v1.2.1-test", "v1.2.0"), update::UPDATE_STATE_AVAILABLE);
  EXPECT_EQ(offer_state("v1.2.1-rc2", "v1.2.1-rc1"), update::UPDATE_STATE_NO_UPDATE);
}

TEST(EmonTxManifest, OfferStateUnorderedVersionsThatDiffer) {
  EXPECT_EQ(offer_state("nightly", "v1.2.0"), update::UPDATE_STATE_AVAILABLE);
  EXPECT_EQ(offer_state("v1.2.0", "3638275"), update::UPDATE_STATE_AVAILABLE);
}

}  // namespace esphome::emontx::testing
