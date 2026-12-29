#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "esphome/components/wifi/wifi_component.h"
#include "esphome/core/hal.h"
#include "host_hooks.h"

namespace esphome::wifi::testing {
namespace {

constexpr bssid_t BSSID_A = {0x02, 0x00, 0x00, 0x00, 0x00, 0x0A};

struct FilterCase {
  const char *name;
  std::vector<std::string> ssids;
  bool keep_scan_results;
  /// Empty for a full scan.
  std::string filter;
};

class WiFiScanDriverFilterTest : public ::testing::TestWithParam<FilterCase> {
 protected:
  void SetUp() override { host_hooks = HostHooks{}; }
  void TearDown() override { global_wifi_component = this->previous_global_; }

  WiFiComponent *previous_global_{global_wifi_component};
  WiFiComponent wifi_;
};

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

struct LateFullScanCase {
  const char *name;
  bool network_found;
  bool full_list_wanted;
};

class WiFiLateFullScanTest : public ::testing::TestWithParam<LateFullScanCase> {
 protected:
  void SetUp() override { host_hooks = HostHooks{}; }
  void TearDown() override { global_wifi_component = this->previous_global_; }

  WiFiComponent *previous_global_{global_wifi_component};
  WiFiComponent wifi_;
};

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

struct FallbackApCase {
  const char *name;
  uint32_t ap_timeout;
  bool connected;
  std::string filter;
};

class WiFiFallbackApFilterTest : public ::testing::TestWithParam<FallbackApCase> {
 protected:
  void SetUp() override { host_hooks = HostHooks{}; }
  void TearDown() override { global_wifi_component = this->previous_global_; }

  WiFiComponent *previous_global_{global_wifi_component};
  WiFiComponent wifi_;
};

TEST_P(WiFiFallbackApFilterTest, ScansInFullJustBeforeTheApOpens) {
  const FallbackApCase &param = GetParam();
  this->wifi_.add_sta(make_ap("home"));
  this->wifi_.set_ap(make_ap("fallback"));
  this->wifi_.set_ap_timeout(param.ap_timeout);
  if (param.connected) {
    host_hooks.scan_results = {make_result("home", BSSID_A)};
    this->wifi_.start_scanning();
    this->wifi_.check_scanning_finished(millis());
    host_hooks.connect_status = WiFiSTAConnectStatus::CONNECTED;
    this->wifi_.check_connecting_finished(millis());
    ASSERT_TRUE(this->wifi_.is_connected());
  }

  this->wifi_.start_scanning();

  EXPECT_EQ(host_hooks.scan_filter, param.filter);
}

INSTANTIATE_TEST_SUITE_P(Timeouts, WiFiFallbackApFilterTest,
                         ::testing::Values(FallbackApCase{"Due", 5000, false, ""},
                                           FallbackApCase{"NotYetDue", 90000, false, "home"},
                                           FallbackApCase{"Disabled", 0, false, "home"},
                                           FallbackApCase{"Connected", 5000, true, "home"}),
                         [](const ::testing::TestParamInfo<FallbackApCase> &info) { return info.param.name; });

TEST(WiFiFallbackApDueTest, OnlyWhenAScanWouldStillRun) {
  EXPECT_FALSE(fallback_ap_due_during_scan(90000, 0));
  EXPECT_FALSE(fallback_ap_due_during_scan(90000, 79999));
  EXPECT_TRUE(fallback_ap_due_during_scan(90000, 80000));
  EXPECT_TRUE(fallback_ap_due_during_scan(90000, 90000));
  EXPECT_FALSE(fallback_ap_due_during_scan(90000, 90001));  // overdue: the AP could not start
  EXPECT_TRUE(fallback_ap_due_during_scan(5000, 0));
}

INSTANTIATE_TEST_SUITE_P(Portal, WiFiLateFullScanTest,
                         ::testing::Values(LateFullScanCase{"OpensNetworkMissing", false, true},
                                           LateFullScanCase{"OpensNetworkFound", true, true},
                                           LateFullScanCase{"StaysClosedNetworkMissing", false, false},
                                           LateFullScanCase{"StaysClosedNetworkFound", true, false}),
                         [](const ::testing::TestParamInfo<LateFullScanCase> &info) { return info.param.name; });

INSTANTIATE_TEST_SUITE_P(
    Networks, WiFiScanDriverFilterTest,
    ::testing::Values(FilterCase{"NoNetworks", {}, false, ""}, FilterCase{"OneSsid", {"home"}, false, "home"},
                      FilterCase{"LongestSsid", {std::string(32, 'a')}, false, std::string(32, 'a')},
                      FilterCase{"SsidTooLongForTheDriver", {std::string(33, 'a')}, false, ""},
                      FilterCase{"TwoSsids", {"home", "guest"}, false, ""}, FilterCase{"BssidOnly", {""}, false, ""},
                      FilterCase{"ResultsWantedElsewhere", {"home"}, true, ""}),
    [](const ::testing::TestParamInfo<FilterCase> &info) { return info.param.name; });

}  // namespace
}  // namespace esphome::wifi::testing
