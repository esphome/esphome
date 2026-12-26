#include <gtest/gtest.h>

#include <utility>
#include <vector>

#include "esphome/components/wifi/wifi_component.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "host_hooks.h"

namespace esphome::wifi::testing {
namespace {

constexpr bssid_t BSSID_A = {0x02, 0x00, 0x00, 0x00, 0x00, 0x0A};
constexpr bssid_t BSSID_B = {0x02, 0x00, 0x00, 0x00, 0x00, 0x0B};
// Longer than any attempt is given, so the attempt in progress fails
constexpr uint32_t ATTEMPT_TIMEOUT_MS = 120000;
// WIFI_SCAN_RETRY_INTERVAL_MS and WIFI_SCAN_TIMEOUT_MS
constexpr uint32_t SCAN_RETRY_MS = 500;
constexpr uint32_t SCAN_TIMEOUT_MS = 31000;

class WiFiRetryPhaseTest : public ::testing::Test {
 protected:
  void SetUp() override { host_hooks = HostHooks{}; }
  // The constructor points the global at this instance, which the other components' tests must not see
  void TearDown() override { global_wifi_component = this->previous_global_; }

  void add_network_(const WiFiAP &ap) { this->wifi_.add_sta(ap); }

  /// Runs a scan that finds these networks, then handles its results.
  void scan_(std::vector<WiFiScanResult> results) {
    host_hooks.scan_results = std::move(results);
    this->wifi_.start_scanning();
    this->wifi_.check_scanning_finished(millis());
  }

  WiFiComponent *previous_global_{global_wifi_component};
  WiFiComponent wifi_;
};

TEST_F(WiFiRetryPhaseTest, ScanThatFindsTheNetworkConnectsToItsBssid) {
  this->add_network_(make_ap("home"));

  this->scan_({make_result("home", BSSID_A)});

  ASSERT_EQ(host_hooks.connects, 1);
  EXPECT_TRUE(host_hooks.last_connect.has_bssid());
  EXPECT_EQ(host_hooks.last_connect.get_bssid(), BSSID_A);
}

TEST_F(WiFiRetryPhaseTest, RefusedScanIsAskedForAgain) {
  this->add_network_(make_ap("home"));
  host_hooks.scan_start_ok = false;
  this->scan_({make_result("home", BSSID_A)});
  const uint32_t start = millis();

  // Not on every loop
  this->wifi_.check_scanning_finished(start + SCAN_RETRY_MS / 2);
  EXPECT_EQ(host_hooks.scans, 1);
  this->wifi_.check_scanning_finished(start + SCAN_RETRY_MS);
  this->wifi_.check_scanning_finished(start + SCAN_RETRY_MS + SCAN_RETRY_MS / 2);
  EXPECT_EQ(host_hooks.scans, 2);
  EXPECT_EQ(host_hooks.connects, 0);

  host_hooks.scan_start_ok = true;
  this->wifi_.check_scanning_finished(start + 2 * SCAN_RETRY_MS);
  EXPECT_EQ(host_hooks.scans, 3);
  this->wifi_.check_scanning_finished(start + 2 * SCAN_RETRY_MS);
  ASSERT_EQ(host_hooks.connects, 1);
  EXPECT_EQ(host_hooks.last_connect.get_bssid(), BSSID_A);
}

TEST_F(WiFiRetryPhaseTest, LoopAsksAgainForARefusedScanByItsOwnTime) {
  this->add_network_(make_ap("home"));
  host_hooks.scan_start_ok = false;
  // The host's clock is far past the reboot timeout, and a reboot exits the test binary
  this->wifi_.set_reboot_timeout(0);
  this->wifi_.start_scanning();
  ASSERT_EQ(host_hooks.scans, 1);

  // Only the loop's time moves on
  LoopBlockingGuard clock{nullptr, nullptr, millis() + SCAN_RETRY_MS};
  this->wifi_.loop();
  EXPECT_EQ(host_hooks.scans, 2);
}

TEST_F(WiFiRetryPhaseTest, ScanStartedAfterTheLoopTimeIsNotTimedOut) {
  this->add_network_(make_ap("home"));
  host_hooks.scan_start_ok = false;
  // A trigger in this loop pass starts the scan after the loop's time was taken
  const uint32_t loop_time = millis() - 10;
  this->wifi_.start_scanning();
  const uint32_t started = millis();

  this->wifi_.check_scanning_finished(loop_time);
  EXPECT_EQ(host_hooks.scans, 1);
  this->wifi_.check_scanning_finished(started + SCAN_RETRY_MS);
  EXPECT_EQ(host_hooks.scans, 2);
  EXPECT_EQ(host_hooks.connects, 0);
}

TEST_F(WiFiRetryPhaseTest, ScanThatStartsLateGetsItsWholeTimeout) {
  this->add_network_(make_ap("home"));
  host_hooks.scan_start_ok = false;
  this->scan_({});
  const uint32_t accepted = millis() + SCAN_TIMEOUT_MS - SCAN_RETRY_MS;

  host_hooks.scan_start_ok = true;
  host_hooks.scan_finishes = false;
  this->wifi_.check_scanning_finished(accepted);
  ASSERT_EQ(host_hooks.scans, 2);

  this->wifi_.check_scanning_finished(accepted + SCAN_TIMEOUT_MS);
  EXPECT_EQ(host_hooks.scans, 2);
  // The timeout ends it, and the retry starts over with a new scan
  this->wifi_.check_scanning_finished(accepted + SCAN_TIMEOUT_MS + 1);
  EXPECT_EQ(host_hooks.scans, 3);
}

TEST_F(WiFiRetryPhaseTest, ScanThatIsNeverStartedEndsInAHiddenAttempt) {
  this->add_network_(make_ap("home"));
  host_hooks.scan_start_ok = false;
  this->scan_({});

  // The first timeout starts over with a new scan, the next one tries without
  this->wifi_.check_scanning_finished(millis() + SCAN_TIMEOUT_MS + SCAN_RETRY_MS);
  EXPECT_EQ(host_hooks.connects, 0);
  this->wifi_.check_scanning_finished(millis() + SCAN_TIMEOUT_MS + SCAN_RETRY_MS);
  ASSERT_EQ(host_hooks.connects, 1);
  EXPECT_EQ(host_hooks.last_connect.get_ssid(), "home");
  EXPECT_FALSE(host_hooks.last_connect.has_bssid());
}

TEST_F(WiFiRetryPhaseTest, NetworkMissingFromScanIsTriedAsHidden) {
  this->add_network_(make_ap("home"));

  this->scan_({make_result("neighbour", BSSID_B)});

  ASSERT_EQ(host_hooks.connects, 1);
  EXPECT_EQ(host_hooks.last_connect.get_ssid(), "home");
  EXPECT_FALSE(host_hooks.last_connect.has_bssid());
}

TEST_F(WiFiRetryPhaseTest, HiddenRetryKeepsThePinnedBssidOnAnyChannel) {
  WiFiAP ap = make_ap("home");
  ap.set_bssid(BSSID_A);
  ap.set_channel(6);
  this->add_network_(ap);

  // The SSID is not in the scan at all, so the retry probes for it as a hidden network
  this->scan_({make_result("neighbour", BSSID_B)});

  ASSERT_EQ(host_hooks.connects, 1);
  EXPECT_EQ(host_hooks.last_connect.get_ssid(), "home");
  ASSERT_TRUE(host_hooks.last_connect.has_bssid());
  EXPECT_EQ(host_hooks.last_connect.get_bssid(), BSSID_A);
  // The channel is dropped so a moved AP is still found
  EXPECT_FALSE(host_hooks.last_connect.has_channel());
}

TEST_F(WiFiRetryPhaseTest, ExplicitHiddenNetworkKeepsThePinnedBssidOnAnyChannel) {
  WiFiAP ap = make_ap("home");
  ap.set_hidden(true);
  ap.set_bssid(BSSID_A);
  ap.set_channel(6);
  this->add_network_(ap);

  this->wifi_.start();

  ASSERT_EQ(host_hooks.connects, 1);
  ASSERT_TRUE(host_hooks.last_connect.has_bssid());
  EXPECT_EQ(host_hooks.last_connect.get_bssid(), BSSID_A);
  // The channel is dropped so a moved AP is still found
  EXPECT_FALSE(host_hooks.last_connect.has_channel());
}

TEST_F(WiFiRetryPhaseTest, PinnedBssidMissingFromScanRestartsAtOnce) {
  WiFiAP ap = make_ap("home");
  ap.set_bssid(BSSID_A);
  this->add_network_(ap);

  // The SSID is visible, but on another access point, so no hidden network is left to try
  this->scan_({make_result("home", BSSID_B)});

  // The adapter restarts now instead of after the scan timeout
  EXPECT_EQ(host_hooks.station_offs, 1);
  EXPECT_EQ(host_hooks.connects, 0);
}

TEST_F(WiFiRetryPhaseTest, NewNetworkIsNotRetriedWithResultsOfAScanMadeWithoutIt) {
  // improv_serial scans for its network list before any network is configured
  host_hooks.scan_results = {make_result("neighbour", BSSID_B)};
  this->wifi_.start_scanning();

  const WiFiAP home = make_ap("home");
  this->wifi_.set_sta(home);
  this->wifi_.start_connecting(home);
  this->wifi_.check_connecting_finished(millis() + ATTEMPT_TIMEOUT_MS);

  // The retry scans again; it does not join the best held result
  EXPECT_EQ(host_hooks.scans, 2);
  EXPECT_EQ(host_hooks.last_connect.get_ssid(), "home");
}

TEST_F(WiFiRetryPhaseTest, NewNetworkIsNotRetriedWithResultsThatMatchedTheOldOne) {
  this->add_network_(make_ap("home"));
  this->scan_({make_result("home", BSSID_A)});
  ASSERT_EQ(host_hooks.scans, 1);

  const WiFiAP other = make_ap("other");
  this->wifi_.set_sta(other);
  this->wifi_.start_connecting(other);
  this->wifi_.check_connecting_finished(millis() + ATTEMPT_TIMEOUT_MS);

  // Already past the scan phase, so the retry probes for the new network without the old one's BSSID
  EXPECT_EQ(host_hooks.last_connect.get_ssid(), "other");
  EXPECT_FALSE(host_hooks.last_connect.has_bssid());
}

TEST_F(WiFiRetryPhaseTest, ConnectAttemptsCountJoinsThatStart) {
  const WiFiAP home = make_ap("home");
  this->wifi_.set_sta(home);
  EXPECT_EQ(this->wifi_.get_connect_attempts(), 0);

  this->wifi_.start_connecting(home);
  EXPECT_EQ(this->wifi_.get_connect_attempts(), 1);
  // A join that fails to start is not counted
  host_hooks.connect_ok = false;
  this->wifi_.start_connecting(home);
  EXPECT_EQ(this->wifi_.get_connect_attempts(), 1);
  host_hooks.connect_ok = true;
  this->wifi_.start_connecting(home);
  EXPECT_EQ(this->wifi_.get_connect_attempts(), 2);

  this->wifi_.set_sta(home);
  EXPECT_EQ(this->wifi_.get_connect_attempts(), 0);
}

TEST_F(WiFiRetryPhaseTest, ConnectAttemptsStopAtTheMaximum) {
  const WiFiAP home = make_ap("home");
  this->wifi_.set_sta(home);
  for (int i = 0; i < 300; i++)
    this->wifi_.start_connecting(home);
  EXPECT_EQ(this->wifi_.get_connect_attempts(), UINT8_MAX);
}

TEST_F(WiFiRetryPhaseTest, RetryWithoutAJoinIsNotCounted) {
  WiFiAP ap = make_ap("home");
  ap.set_bssid(BSSID_A);
  this->wifi_.set_sta(ap);

  // The pinned access point is missing, so the retry restarts the adapter without a join
  this->scan_({make_result("home", BSSID_B)});

  ASSERT_EQ(host_hooks.connects, 0);
  EXPECT_EQ(this->wifi_.get_connect_attempts(), 0);
}

}  // namespace
}  // namespace esphome::wifi::testing
