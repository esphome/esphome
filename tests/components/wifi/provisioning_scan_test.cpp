#include <gtest/gtest.h>

#include <string>

#include "esphome/components/wifi/wifi_component.h"
#include "esphome/core/hal.h"
#include "host_hooks.h"

#ifdef USE_IMPROV_BLE
#include "esphome/components/improv_ble/improv_ble_component.h"
#endif

namespace esphome::wifi::testing {
namespace {

constexpr bssid_t BSSID_A = {0x02, 0x00, 0x00, 0x00, 0x00, 0x0A};
// Enough retries for several whole retry cycles
constexpr int RETRIES = 60;

class WiFiProvisioningScanBase : public ::testing::Test {
 protected:
  void SetUp() override { host_hooks = HostHooks{}; }
  void TearDown() override { global_wifi_component = this->previous_global_; }

  /// Fails every attempt for `retries` retries, letting each scan end. Returns the scans started.
  int fail_attempts_(int retries) {
    const int scans = host_hooks.scans;
    for (int i = 0; i < retries; i++) {
      if (this->wifi_.is_scanning()) {
        this->wifi_.check_scanning_finished(millis());
      } else {
        this->wifi_.retry_connect();
      }
    }
    return host_hooks.scans - scans;
  }

  WiFiComponent *previous_global_{global_wifi_component};
  WiFiComponent wifi_;
};

struct ScanStateCase {
  const char *name;
  bool stored_network;
  bool scan_finishes;
  bool scanning;
};

class WiFiScanStateTest : public WiFiProvisioningScanBase, public ::testing::WithParamInterface<ScanStateCase> {};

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

#ifdef USE_IMPROV_BLE
class WiFiImprovScanBase : public WiFiProvisioningScanBase {
 protected:
  void SetUp() override {
    WiFiProvisioningScanBase::SetUp();
    improv_ble::global_improv_component = &this->improv_;
    this->wifi_.add_sta(make_ap("home"));
    host_hooks.scan_results = {make_result("home", BSSID_A)};
  }
  void TearDown() override {
    improv_ble::global_improv_component = nullptr;
    WiFiProvisioningScanBase::TearDown();
  }

  improv_ble::ImprovBLEComponent improv_;
};

struct ImprovStartCase {
  const char *name;
  int starts;
};

class WiFiImprovScanTest : public WiFiImprovScanBase, public ::testing::WithParamInterface<ImprovStartCase> {};

// Each start gets one scan for its network list; every other retry cycle stays blind
TEST_P(WiFiImprovScanTest, OneScanPerImprovStart) {
  const ImprovStartCase &param = GetParam();
  this->fail_attempts_(RETRIES);  // the stored password no longer works
  this->improv_.start();
  this->improv_.activate();
  if (param.starts == 0)
    this->fail_attempts_(RETRIES);  // the scan of an earlier start
  ASSERT_TRUE(this->improv_.is_active());

  int scans = this->fail_attempts_(RETRIES);
  for (int start = 1; start < param.starts; start++) {
    this->improv_.stop();  // its timeout or the authorizer
    this->improv_.start();
    this->improv_.activate();
    scans += this->fail_attempts_(RETRIES);
  }

  EXPECT_EQ(scans, param.starts);
  EXPECT_EQ(host_hooks.scan_filter, "");  // the whole list
  const int connects = host_hooks.connects;
  this->fail_attempts_(RETRIES);
  EXPECT_GT(host_hooks.connects, connects);  // the blind retries go on
}

INSTANTIATE_TEST_SUITE_P(Starts, WiFiImprovScanTest,
                         ::testing::Values(ImprovStartCase{"ScannedBefore", 0}, ImprovStartCase{"StartedOnce", 1},
                                           ImprovStartCase{"StartedTwice", 2}),
                         [](const ::testing::TestParamInfo<ImprovStartCase> &info) { return info.param.name; });

TEST_F(WiFiImprovScanBase, WithoutImprovEveryRetryCycleScans) { EXPECT_GT(this->fail_attempts_(RETRIES), 1); }

// Credentials that Improv sends during its scan are tried, and the end of the scan tries nothing else
TEST_F(WiFiImprovScanBase, CredentialsSentDuringTheScanAreTried) {
  this->fail_attempts_(RETRIES);
  this->improv_.start();
  this->improv_.activate();
  host_hooks.scan_finishes = false;
  const int scans = host_hooks.scans;
  for (int i = 0; i < RETRIES && host_hooks.scans == scans; i++)
    this->wifi_.retry_connect();
  ASSERT_EQ(host_hooks.scans, scans + 1);
  ASSERT_TRUE(this->wifi_.is_scanning());

  // What improv_ble does with the settings it receives
  const WiFiAP sta = make_ap("new");
  this->wifi_.set_sta(sta);
  this->wifi_.start_connecting(sta);
  const int connects = host_hooks.connects;
  host_hooks.scan_done_event = true;
  host_hooks.connect_status = WiFiSTAConnectStatus::CONNECTED;
  for (int i = 0; i < 3; i++)
    this->wifi_.loop();

  EXPECT_TRUE(this->wifi_.is_connected());
  EXPECT_EQ(host_hooks.connects, connects);
  EXPECT_EQ(std::string(host_hooks.last_connect.get_ssid().c_str()), "new");
}
#endif

}  // namespace
}  // namespace esphome::wifi::testing
