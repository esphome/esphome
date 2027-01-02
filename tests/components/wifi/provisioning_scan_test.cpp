#include <gtest/gtest.h>

#include "esphome/components/wifi/wifi_component.h"
#include "esphome/core/hal.h"
#include "host_hooks.h"

namespace esphome::wifi::testing {
namespace {

constexpr bssid_t BSSID_A = {0x02, 0x00, 0x00, 0x00, 0x00, 0x0A};

struct ScanStateCase {
  const char *name;
  bool stored_network;
  bool scan_start_ok;
  bool scan_finishes;
  uint32_t wait_ms;
  bool scanning;
};

class WiFiScanStateTest : public ::testing::TestWithParam<ScanStateCase> {
 protected:
  void SetUp() override { host_hooks = HostHooks{}; }
  void TearDown() override { global_wifi_component = this->previous_global_; }

  WiFiComponent *previous_global_{global_wifi_component};
  WiFiComponent wifi_;
};

// Without a stored network nothing takes the state off scanning once the scan ends, so a later list request must
// not wait for a scan that no longer runs, was refused or never reported
TEST_P(WiFiScanStateTest, ScanningOnlyWhileTheRetryCycleScans) {
  const ScanStateCase &param = GetParam();
  if (param.stored_network)
    this->wifi_.add_sta(make_ap("home"));
  host_hooks.scan_start_ok = param.scan_start_ok;
  host_hooks.scan_finishes = param.scan_finishes;
  host_hooks.scan_results = {make_result("home", BSSID_A)};

  this->wifi_.start_scanning();
  delay(param.wait_ms);

  EXPECT_EQ(this->wifi_.is_scanning(), param.scanning);
}

INSTANTIATE_TEST_SUITE_P(Scans, WiFiScanStateTest,
                         ::testing::Values(ScanStateCase{"NoNetworkScanEnded", false, true, true, 0, false},
                                           ScanStateCase{"NoNetworkScanRunning", false, true, false, 0, true},
                                           ScanStateCase{"NoNetworkScanRefused", false, false, false, 0, false},
                                           ScanStateCase{"NoNetworkScanLost", false, true, false, 32000, false},
                                           ScanStateCase{"StoredNetworkScanRunning", true, true, false, 0, true},
                                           ScanStateCase{"StoredNetworkScanRefused", true, false, false, 0, true}),
                         [](const ::testing::TestParamInfo<ScanStateCase> &info) { return info.param.name; });

}  // namespace
}  // namespace esphome::wifi::testing
