#include <gtest/gtest.h>

#include "esphome/components/wifi/wifi_component.h"
#include "esphome/core/hal.h"
#include "host_hooks.h"

namespace esphome::wifi::testing {
namespace {

constexpr bssid_t BSSID_A = {0x02, 0x00, 0x00, 0x00, 0x00, 0x0A};
constexpr bssid_t BSSID_B = {0x02, 0x00, 0x00, 0x00, 0x00, 0x0B};

class WiFiRoamingBase : public ::testing::Test {
 protected:
  void SetUp() override { host_hooks = HostHooks{}; }
  void TearDown() override { global_wifi_component = this->previous_global_; }

  /// Joins "home" on BSSID_A, pinned there when `pinned` is set.
  void connect_(bool pinned) {
    WiFiAP ap = make_ap("home");
    if (pinned)
      ap.set_bssid(BSSID_A);
    host_hooks.bssid = BSSID_A;
    this->wifi_.add_sta(ap);
    host_hooks.scan_results = {make_result("home", BSSID_A)};
    this->wifi_.start_scanning();
    this->wifi_.check_scanning_finished(millis());
    host_hooks.connect_status = WiFiSTAConnectStatus::CONNECTED;
    this->wifi_.check_connecting_finished(millis());
    ASSERT_TRUE(this->wifi_.is_connected());
  }

  WiFiComponent *previous_global_{global_wifi_component};
  WiFiComponent wifi_;
};

class WiFiRoamingTest : public WiFiRoamingBase, public ::testing::WithParamInterface<bool> {};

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

struct RoamCase {
  const char *name;
  /// The station's own reading right after the scan, and what the scan saw for the connected and the other AP;
  /// NOT_IN_SCAN leaves the connected AP out of the scan.
  int8_t station_rssi;
  int8_t connected_in_scan;
  int8_t other_in_scan;
  bool roams;
};

constexpr int8_t NOT_IN_SCAN = WIFI_RSSI_DISCONNECTED;

class WiFiRoamSignalTest : public WiFiRoamingBase, public ::testing::WithParamInterface<RoamCase> {};

TEST_P(WiFiRoamSignalTest, ComparesTheScanReadings) {
  const RoamCase &roam = GetParam();
  this->connect_(false);
  host_hooks.rssi = roam.station_rssi;
  host_hooks.scan_results = {make_result("home", BSSID_B, roam.other_in_scan)};
  if (roam.connected_in_scan != NOT_IN_SCAN)
    host_hooks.scan_results.push_back(make_result("home", BSSID_A, roam.connected_in_scan));
  const int connects = host_hooks.connects;

  this->wifi_.force_roam_check();
  this->wifi_.loop();

  EXPECT_EQ(host_hooks.connects - connects, roam.roams ? 1 : 0);
  if (roam.roams)
    EXPECT_EQ(host_hooks.last_connect.get_bssid(), BSSID_B);
}

INSTANTIATE_TEST_SUITE_P(Signal, WiFiRoamSignalTest,
                         ::testing::Values(
                             // Issue 24685: the station reads -72 after the scan, the scan saw -47 against -62
                             RoamCase{"LowReadingAfterScanStays", -72, -47, -62, false},
                             // The scan's reading of the connected AP can be far too low as well
                             RoamCase{"LowReadingInScanStays", -50, -79, -62, false},
                             RoamCase{"StrongerAPStillRoams", -70, -72, -55, true},
                             RoamCase{"LessThanTenDbStays", -60, -60, -51, false},
                             // A scan that missed the connected AP falls back to the station's own reading
                             RoamCase{"MissedConnectedUsesStationRoams", -75, NOT_IN_SCAN, -60, true},
                             RoamCase{"MissedConnectedUsesStationStays", -60, NOT_IN_SCAN, -55, false}),
                         [](const ::testing::TestParamInfo<RoamCase> &info) { return info.param.name; });

}  // namespace
}  // namespace esphome::wifi::testing
