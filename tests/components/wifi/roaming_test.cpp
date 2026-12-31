#include <gtest/gtest.h>

#include "esphome/components/wifi/wifi_component.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "host_hooks.h"

namespace esphome::wifi::testing {
namespace {

constexpr bssid_t BSSID_A = {0x02, 0x00, 0x00, 0x00, 0x00, 0x0A};
constexpr bssid_t BSSID_B = {0x02, 0x00, 0x00, 0x00, 0x00, 0x0B};
constexpr bssid_t BSSID_C = {0x02, 0x00, 0x00, 0x00, 0x00, 0x0C};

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

  /// Joins "home" with a second network configured, then starts the roaming scan that only looks for "home".
  void start_filtered_roam_scan_(bool finishes = true) {
    this->wifi_.add_sta(make_ap("guest"));
    this->connect_(false);
    host_hooks.scan_finishes = finishes;
    this->wifi_.force_roam_check();
    ASSERT_EQ(host_hooks.scan_filter, "home");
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

TEST_F(WiFiRoamingBase, NetworkListScanKeepsTheConnectionAndTheResults) {
  this->connect_(false);
  const int connects = host_hooks.connects;
  // The stronger access point must not cause a roam
  host_hooks.rssi = -80;
  host_hooks.events_processed = true;
  host_hooks.scan_results = {make_result("home", BSSID_A, -80), make_result("home", BSSID_B, -40),
                             make_result("other", BSSID_C, -60)};

  ASSERT_TRUE(this->wifi_.start_network_list_scan());
  EXPECT_FALSE(this->wifi_.is_network_list_ready());
  const int scans = host_hooks.scans;
  EXPECT_TRUE(this->wifi_.start_network_list_scan());
  EXPECT_EQ(host_hooks.scans, scans);
  this->wifi_.loop();

  EXPECT_TRUE(this->wifi_.is_network_list_ready());
  EXPECT_TRUE(this->wifi_.is_connected());
  EXPECT_EQ(host_hooks.connects, connects);
  EXPECT_EQ(this->wifi_.get_scan_result().size(), 3u);  // also the network that is not configured

  this->wifi_.end_network_list_scan();
  EXPECT_FALSE(this->wifi_.is_network_list_ready());
  EXPECT_TRUE(this->wifi_.get_scan_result().empty());
}

TEST_F(WiFiRoamingBase, NetworkListScanNeedsAConnectionAndADriverThatStarts) {
  EXPECT_FALSE(this->wifi_.start_network_list_scan());
  this->connect_(false);
  host_hooks.scan_start_ok = false;
  EXPECT_FALSE(this->wifi_.start_network_list_scan());
  EXPECT_FALSE(this->wifi_.is_roaming_scan_active());
}

TEST_F(WiFiRoamingBase, DisablingEndsTheNetworkListScan) {
  this->connect_(false);
  host_hooks.scan_finishes = false;
  ASSERT_TRUE(this->wifi_.start_network_list_scan());

  this->wifi_.disable();

  EXPECT_TRUE(this->wifi_.is_network_list_ready());
  this->wifi_.end_network_list_scan();
  EXPECT_FALSE(this->wifi_.start_network_list_scan());
}

TEST_F(WiFiRoamingBase, LostConnectionEndsTheNetworkListScanAndKeepsTheReconnectResults) {
  this->connect_(false);
  this->wifi_.set_reboot_timeout(0);
  host_hooks.scan_finishes = false;
  ASSERT_TRUE(this->wifi_.start_network_list_scan());

  host_hooks.scan_finishes = true;  // the scan of the reconnect
  host_hooks.connect_status = WiFiSTAConnectStatus::IDLE;
  host_hooks.events_processed = true;
  this->wifi_.loop();

  EXPECT_FALSE(this->wifi_.is_connected());
  EXPECT_TRUE(this->wifi_.is_network_list_ready());
  this->wifi_.end_network_list_scan();
  EXPECT_FALSE(this->wifi_.get_scan_result().empty());
}

class WiFiRoamScanFilterTest : public WiFiRoamingBase, public ::testing::WithParamInterface<bool> {};

TEST_P(WiFiRoamScanFilterTest, FiltersByTheCurrentNetwork) {
  const bool keep_scan_results = GetParam();
  this->wifi_.add_sta(make_ap("guest"));
  this->wifi_.set_keep_scan_results(keep_scan_results);
  this->connect_(false);
  // Any configured network could have been joined
  EXPECT_EQ(host_hooks.scan_filter, "");

  this->wifi_.force_roam_check();

  ASSERT_TRUE(this->wifi_.is_roaming_scan_active());
  EXPECT_EQ(host_hooks.scan_filter, keep_scan_results ? "" : "home");
}

INSTANTIATE_TEST_SUITE_P(KeepScanResults, WiFiRoamScanFilterTest, ::testing::Bool());

TEST_F(WiFiRoamingBase, LeftoverRoamScanIsNotUsedToConnect) {
  this->start_filtered_roam_scan_();

  // The connection drops and the driver refuses the connect scan, so the roaming results are still pending
  host_hooks.connect_status = WiFiSTAConnectStatus::IDLE;
  host_hooks.scan_start_ok = false;
  this->wifi_.retry_connect();
  host_hooks.scan_start_ok = true;
  const int scans = host_hooks.scans;
  const int connects = host_hooks.connects;
  this->wifi_.check_scanning_finished(millis());

  EXPECT_EQ(host_hooks.scans, scans + 1);
  EXPECT_EQ(host_hooks.scan_filter, "");
  EXPECT_EQ(host_hooks.connects, connects);
}

TEST_F(WiFiRoamingBase, LateRoamResultsAreDroppedWhileTheDriverRefusesScans) {
  this->start_filtered_roam_scan_(false);

  host_hooks.connect_status = WiFiSTAConnectStatus::IDLE;
  host_hooks.scan_start_ok = false;
  this->wifi_.retry_connect();
  const int scans = host_hooks.scans;
  host_hooks.scan_done_event = true;
  LoopBlockingGuard clock{nullptr, nullptr, millis()};
  this->wifi_.loop();

  // Kept results would mark "home" as visible, and the hidden retry would skip it
  EXPECT_EQ(host_hooks.scans, scans + 1);
  EXPECT_TRUE(this->wifi_.get_scan_result().empty());
}

TEST_F(WiFiRoamingBase, ConnectScanEndsTheRoam) {
  this->start_filtered_roam_scan_();

  this->wifi_.start_scanning();

  EXPECT_FALSE(this->wifi_.is_roaming_scan_active());
  EXPECT_EQ(host_hooks.scan_filter, "");
}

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
