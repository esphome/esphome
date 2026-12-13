#include <gtest/gtest.h>

#include "esphome/components/wifi/wifi_component.h"
#include "esphome/core/hal.h"
#include "host_hooks.h"

namespace esphome::wifi::testing {
namespace {

constexpr bssid_t BSSID_A = {0x02, 0x00, 0x00, 0x00, 0x00, 0x0A};

class WiFiRoamingTest : public ::testing::TestWithParam<bool> {
 protected:
  void SetUp() override { host_hooks = HostHooks{}; }
  void TearDown() override { global_wifi_component = this->previous_global_; }

  /// Joins "home" on BSSID_A, pinned there when `pinned` is set.
  void connect_(bool pinned) {
    WiFiAP ap = make_ap("home");
    if (pinned)
      ap.set_bssid(BSSID_A);
    this->wifi_.add_sta(ap);
    host_hooks.scan_results = {make_result("home", BSSID_A)};
    this->wifi_.start_scanning();
    this->wifi_.check_scanning_finished();
    host_hooks.connect_status = WiFiSTAConnectStatus::CONNECTED;
    host_hooks.connected_ssid = "home";
    this->wifi_.check_connecting_finished(millis());
    ASSERT_TRUE(this->wifi_.is_connected());
  }

  WiFiComponent *previous_global_{global_wifi_component};
  WiFiComponent wifi_;
};

TEST_P(WiFiRoamingTest, RoamCheckScansOnlyWhenTheBssidIsNotPinned) {
  const bool pinned = GetParam();
  this->connect_(pinned);
  const int scans = host_hooks.scans;

  this->wifi_.force_roam_check();

  // A pinned network must never look for another access point to move to
  EXPECT_EQ(host_hooks.scans - scans, pinned ? 0 : 1);
  EXPECT_EQ(this->wifi_.is_roaming_scan_active(), !pinned);
}

INSTANTIATE_TEST_SUITE_P(Pinned, WiFiRoamingTest, ::testing::Bool(),
                         [](const ::testing::TestParamInfo<bool> &info) { return info.param ? "Pinned" : "Unpinned"; });

}  // namespace
}  // namespace esphome::wifi::testing
