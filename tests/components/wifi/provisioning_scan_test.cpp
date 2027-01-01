#include <gtest/gtest.h>

#include "esphome/components/wifi/wifi_component.h"
#include "host_hooks.h"

namespace esphome::wifi::testing {
namespace {

constexpr bssid_t BSSID_A = {0x02, 0x00, 0x00, 0x00, 0x00, 0x0A};

struct ScanStateCase {
  const char *name;
  bool stored_network;
  bool scan_finishes;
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
// not wait for a scan that no longer runs
TEST_P(WiFiScanStateTest, ScanningOnlyWhileTheRetryCycleScans) {
  const ScanStateCase &param = GetParam();
  if (param.stored_network)
    this->wifi_.add_sta(make_ap("home"));
  host_hooks.scan_finishes = param.scan_finishes;
  host_hooks.scan_results = {make_result("home", BSSID_A)};

  this->wifi_.start_scanning();

  EXPECT_EQ(this->wifi_.is_scanning(), param.scanning);
}

INSTANTIATE_TEST_SUITE_P(Scans, WiFiScanStateTest,
                         ::testing::Values(ScanStateCase{"NoNetworkScanEnded", false, true, false},
                                           ScanStateCase{"NoNetworkScanRunning", false, false, false},
                                           ScanStateCase{"StoredNetworkScanRunning", true, false, true}),
                         [](const ::testing::TestParamInfo<ScanStateCase> &info) { return info.param.name; });

}  // namespace
}  // namespace esphome::wifi::testing
