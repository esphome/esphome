#include <gtest/gtest.h>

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
  EXPECT_FALSE(parse("<html>Sign in to the network</html>", offer));      // not JSON
  EXPECT_FALSE(parse(std::string(VALID).substr(0, 200), offer));          // cut short
  EXPECT_FALSE(parse(NO_SHA256, offer));                                  // no checksum
  EXPECT_FALSE(parse(replaced(VALID, "SAMD21", "ESP32"), offer));         // no SAMD21 build
  EXPECT_FALSE(parse(replaced(VALID, "638645", "63864z"), offer));        // bad hex
  EXPECT_FALSE(parse(replaced(VALID, "7c7206\"", "7c720600\""), offer));  // checksum too long
  EXPECT_FALSE(parse(NO_VERSION, offer));
  EXPECT_EQ(offer.version, "v1.1.1");
}

TEST(EmonTxManifest, OfferState) {
  EXPECT_EQ(offer_state("v1.2.0", "v1.1.1"), update::UPDATE_STATE_AVAILABLE);
  EXPECT_EQ(offer_state("v1.2.0", "v1.2.0"), update::UPDATE_STATE_NO_UPDATE);
  EXPECT_EQ(offer_state("v1.2.0", ""), update::UPDATE_STATE_NO_UPDATE);
  EXPECT_EQ(offer_state("", "v1.2.0"), update::UPDATE_STATE_NO_UPDATE);
}

}  // namespace esphome::emontx::testing
