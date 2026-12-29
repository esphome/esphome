#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "esphome/components/wifi/wifi_component.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "host_hooks.h"

namespace esphome::wifi::testing {
namespace {

constexpr bssid_t BSSID_A = {0x02, 0x00, 0x00, 0x00, 0x00, 0x0A};

class WiFiScanFilterBase : public ::testing::Test {
 protected:
  void SetUp() override { host_hooks = HostHooks{}; }
  void TearDown() override { global_wifi_component = this->previous_global_; }

  WiFiComponent *previous_global_{global_wifi_component};
  WiFiComponent wifi_;
};

struct FilterCase {
  const char *name;
  std::vector<std::string> ssids;
  bool keep_scan_results;
  /// Empty for a full scan.
  std::string filter;
};

class WiFiScanDriverFilterTest : public WiFiScanFilterBase, public ::testing::WithParamInterface<FilterCase> {};

TEST_P(WiFiScanDriverFilterTest, FiltersOnlyWhenOneUsableSsidIsWanted) {
  const FilterCase &param = GetParam();
  for (const std::string &ssid : param.ssids) {
    WiFiAP ap = make_ap(ssid.c_str());
    ap.set_bssid(BSSID_A);  // without an SSID the network is found by its BSSID
    this->wifi_.add_sta(ap);
  }
  this->wifi_.set_keep_scan_results(param.keep_scan_results);

  this->wifi_.start_scanning();

  EXPECT_EQ(host_hooks.scans, 1);
  EXPECT_EQ(host_hooks.scan_filter, param.filter);
}

INSTANTIATE_TEST_SUITE_P(
    Networks, WiFiScanDriverFilterTest,
    ::testing::Values(FilterCase{"NoNetworks", {}, false, ""}, FilterCase{"OneSsid", {"home"}, false, "home"},
                      FilterCase{"LongestSsid", {std::string(32, 'a')}, false, std::string(32, 'a')},
                      FilterCase{"SsidTooLongForTheDriver", {std::string(33, 'a')}, false, ""},
                      FilterCase{"TwoSsids", {"home", "guest"}, false, ""}, FilterCase{"BssidOnly", {""}, false, ""},
                      FilterCase{"ResultsWantedElsewhere", {"home"}, true, ""}),
    [](const ::testing::TestParamInfo<FilterCase> &info) { return info.param.name; });

struct LateFullScanCase {
  const char *name;
  bool network_found;
  bool full_list_wanted;
};

class WiFiLateFullScanTest : public WiFiScanFilterBase, public ::testing::WithParamInterface<LateFullScanCase> {};

TEST_P(WiFiLateFullScanTest, FilteredScanIsRepeatedInFullOnlyWhenWanted) {
  const LateFullScanCase &param = GetParam();
  this->wifi_.add_sta(make_ap("home"));
  this->wifi_.start_scanning();
  if (param.network_found)
    host_hooks.scan_results = {make_result("home", BSSID_A)};
  this->wifi_.check_scanning_finished(millis());  // nothing found, scans again
  ASSERT_EQ(host_hooks.scans, 2);
  ASSERT_EQ(host_hooks.scan_filter, "home");

  this->wifi_.set_keep_scan_results(param.full_list_wanted);  // as when the portal opens during the scan
  this->wifi_.check_scanning_finished(millis());

  EXPECT_EQ(host_hooks.scans, param.full_list_wanted ? 3 : 2);
  EXPECT_EQ(host_hooks.connects, param.full_list_wanted ? 0 : 1);
  EXPECT_EQ(host_hooks.scan_filter, param.full_list_wanted ? "" : "home");
}

INSTANTIATE_TEST_SUITE_P(Portal, WiFiLateFullScanTest,
                         ::testing::Values(LateFullScanCase{"OpensNetworkMissing", false, true},
                                           LateFullScanCase{"OpensNetworkFound", true, true},
                                           LateFullScanCase{"StaysClosedNetworkMissing", false, false},
                                           LateFullScanCase{"StaysClosedNetworkFound", true, false}),
                         [](const ::testing::TestParamInfo<LateFullScanCase> &info) { return info.param.name; });

struct PortalScanCase {
  const char *name;
  std::vector<std::string> ssids;
  /// Starting the AP can end the scan without results
  bool cut_off;
};

class WiFiPortalScanTest : public WiFiScanFilterBase, public ::testing::WithParamInterface<PortalScanCase> {};

TEST_P(WiFiPortalScanTest, ScanFromBeforeThePortalIsRepeatedOnce) {
  constexpr uint32_t ap_timeout_ms = 1000;
  const PortalScanCase &param = GetParam();
  for (const std::string &ssid : param.ssids)
    this->wifi_.add_sta(make_ap(ssid.c_str()));
  this->wifi_.set_ap(make_ap("fallback"));
  this->wifi_.set_ap_timeout(ap_timeout_ms);
  host_hooks.scan_finishes = false;
  host_hooks.scan_cut_off = param.cut_off;
  this->wifi_.start_scanning();
  ASSERT_EQ(host_hooks.ap_starts, 0);

  host_hooks.scan_finishes = true;
  host_hooks.scan_results = {make_result("home", BSSID_A)};
  LoopBlockingGuard clock{nullptr, nullptr, App.get_loop_component_start_time() + ap_timeout_ms + 1};
  this->wifi_.loop();
  ASSERT_EQ(host_hooks.ap_starts, 1);
  ASSERT_EQ(host_hooks.scans, 1);

  host_hooks.scan_done_event = true;
  this->wifi_.loop();
  EXPECT_EQ(host_hooks.scans, 2);
  EXPECT_EQ(host_hooks.connects, 0);

  this->wifi_.loop();
  EXPECT_EQ(host_hooks.scans, 2);
  EXPECT_EQ(host_hooks.connects, 1);
}

INSTANTIATE_TEST_SUITE_P(Portal, WiFiPortalScanTest,
                         ::testing::Values(PortalScanCase{"OneNetworkFound", {"home"}, false},
                                           PortalScanCase{"OneNetworkScanCutOff", {"home"}, true},
                                           PortalScanCase{"TwoNetworksFound", {"home", "guest"}, false},
                                           PortalScanCase{"TwoNetworksScanCutOff", {"home", "guest"}, true}),
                         [](const ::testing::TestParamInfo<PortalScanCase> &info) { return info.param.name; });

}  // namespace
}  // namespace esphome::wifi::testing
