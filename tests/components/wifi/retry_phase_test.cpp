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
constexpr bssid_t BSSID_C = {0x02, 0x00, 0x00, 0x00, 0x00, 0x0C};
constexpr bssid_t BSSID_D = {0x02, 0x00, 0x00, 0x00, 0x00, 0x0D};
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

  /// Runs a scan, then refuses every attempt until the adapter restarts: both at the chosen access point and any at
  /// networks missing from the scan. Returns the chosen access point.
  bssid_t scan_and_refuse_(const std::vector<WiFiScanResult> &results) {
    this->scan_(results);
    const bssid_t chosen = host_hooks.last_connect.get_bssid();
    const int restarts = host_hooks.station_offs;
    for (int attempts = 0; attempts < 10 && host_hooks.station_offs == restarts; attempts++)
      this->wifi_.retry_connect();
    // The adapter restarted; this ends the cooldown
    this->wifi_.retry_connect();
    return chosen;
  }

  /// Adds A (pinned, with the priority) and B (same SSID, any access point).
  void add_preferred_and_other_(int8_t priority) {
    WiFiAP pinned = make_ap("home");
    pinned.set_bssid(BSSID_A);
    pinned.set_priority(priority);
    this->add_network_(pinned);
    this->add_network_(make_ap("home"));
  }

  /// Connects to the access point the scan picks, then loses the connection.
  void connect_then_lose_() {
    this->scan_({make_result("home", BSSID_B), make_result("home", BSSID_A)});
    host_hooks.connect_status = WiFiSTAConnectStatus::CONNECTED;
    this->wifi_.check_connecting_finished(millis());
    host_hooks.connect_status = WiFiSTAConnectStatus::IDLE;
    this->wifi_.retry_connect();
  }

  /// Rounds the device spends on a refusing A before it picks B, at most `limit`.
  int rounds_until_other_(int limit, const std::vector<WiFiScanResult> &results = {make_result("home", BSSID_B),
                                                                                   make_result("home", BSSID_A)}) {
    int rounds = 0;
    while (rounds < limit && this->scan_and_refuse_(results) == BSSID_A)
      rounds++;
    return rounds;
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

  this->wifi_.set_keep_scan_results(true);  // otherwise the driver callback drops the neighbour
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
  this->wifi_.set_keep_scan_results(true);  // otherwise the driver callback drops the neighbour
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

TEST_F(WiFiRetryPhaseTest, ConfiguredPriorityStillAppliesAfterTheConnectionIsLost) {
  WiFiAP pinned = make_ap("home");
  pinned.set_bssid(BSSID_A);
  pinned.set_priority(100);
  this->add_network_(pinned);
  this->add_network_(make_ap("home"));
  this->scan_({make_result("home", BSSID_A), make_result("home", BSSID_B)});
  ASSERT_EQ(host_hooks.last_connect.get_bssid(), BSSID_A);
  host_hooks.connect_status = WiFiSTAConnectStatus::CONNECTED;
  this->wifi_.check_connecting_finished(millis());
  ASSERT_FALSE(this->wifi_.has_sta_priority(BSSID_A));

  host_hooks.connect_status = WiFiSTAConnectStatus::IDLE;
  this->wifi_.retry_connect();

  EXPECT_EQ(this->wifi_.get_sta_priority(BSSID_A), 99);
  this->scan_({make_result("home", BSSID_B), make_result("home", BSSID_A)});
  EXPECT_EQ(host_hooks.last_connect.get_bssid(), BSSID_A);
}

TEST_F(WiFiRetryPhaseTest, PreferredAccessPointIsStillFirstAfterAnOutage) {
  WiFiAP pinned = make_ap("home");
  pinned.set_bssid(BSSID_A);
  pinned.set_priority(100);
  this->add_network_(pinned);
  this->add_network_(make_ap("home"));

  for (int i = 1; i <= 10; i++) {
    this->scan_({make_result("neighbour", BSSID_C)});
    // The missing access point is tried as a hidden network, until the adapter restarts
    for (int attempts = 0; attempts < 5 && host_hooks.station_offs < i; attempts++)
      this->wifi_.retry_connect();
    ASSERT_EQ(host_hooks.station_offs, i);
    this->wifi_.retry_connect();
  }
  ASSERT_LT(this->wifi_.get_sta_priority(BSSID_A), 100);

  this->scan_({make_result("home", BSSID_B), make_result("home", BSSID_A)});
  EXPECT_EQ(host_hooks.last_connect.get_bssid(), BSSID_A);
}

TEST_F(WiFiRetryPhaseTest, AccessPointsWithTheSamePriorityTakeTurns) {
  this->add_network_(make_ap("home"));
  const std::vector<WiFiScanResult> results = {make_result("home", BSSID_A), make_result("home", BSSID_B)};
  // An access point that is not seen again keeps its priority, so the list is not cleared
  this->wifi_.set_sta_priority(BSSID_C, 0);

  for (int i = 0; i < 20; i++) {
    const bssid_t first = this->scan_and_refuse_(results);
    EXPECT_NE(this->scan_and_refuse_(results), first);
  }
}

struct RefusalCase {
  const char *name;
  int8_t priority;
  /// Connections to A lost before the refusals start: 0 is a fresh boot.
  int losses;
  /// Rounds on A before B is tried.
  int rounds_on_preferred;
};

class WiFiRefusalTest : public WiFiRetryPhaseTest, public ::testing::WithParamInterface<RefusalCase> {};

// A stays visible but refuses every attempt, so the device must move on to B
TEST_P(WiFiRefusalTest, RefusingPreferredAccessPointIsLeftWithinTwoRounds) {
  const RefusalCase &c = GetParam();
  this->add_preferred_and_other_(c.priority);
  for (int i = 0; i < c.losses; i++)
    this->connect_then_lose_();

  EXPECT_EQ(this->rounds_until_other_(300), c.rounds_on_preferred);
}

INSTANTIATE_TEST_SUITE_P(
    Refusals, WiFiRefusalTest,
    ::testing::Values(RefusalCase{"boot_priority_100", 100, 0, 2}, RefusalCase{"boot_priority_10", 10, 0, 2},
                      RefusalCase{"boot_priority_1", 1, 0, 1}, RefusalCase{"lost_priority_100", 100, 1, 1},
                      RefusalCase{"lost_priority_127", 127, 1, 1}, RefusalCase{"lost_twice_priority_100", 100, 2, 1}),
    [](const ::testing::TestParamInfo<RefusalCase> &info) { return info.param.name; });

TEST_F(WiFiRetryPhaseTest, ConnectionResetsTheRefusalsOfThePreferredAccessPoint) {
  this->add_preferred_and_other_(100);
  ASSERT_EQ(this->rounds_until_other_(300), 2);
  // B accepts, then drops the device while A still refuses
  this->connect_then_lose_();
  ASSERT_EQ(host_hooks.last_connect.get_bssid(), BSSID_B);

  // A gets its configured priority and both rounds back, as after a boot
  EXPECT_EQ(this->rounds_until_other_(300), 2);
}

TEST_F(WiFiRetryPhaseTest, EntriesFromOlderScansDoNotStopTheAccessPointsTakingTurns) {
  this->add_preferred_and_other_(100);
  this->wifi_.set_sta_priority(BSSID_C, -127);
  this->wifi_.set_sta_priority(BSSID_D, 0);
  // A is listed first, so it wins a tie
  const std::vector<WiFiScanResult> results = {make_result("home", BSSID_A), make_result("home", BSSID_B)};
  // Both refuse for long enough to reach the lowest priority
  for (int i = 0; i < 300; i++)
    this->scan_and_refuse_(results);

  // B accepts again, so it must still get its turn
  EXPECT_LE(this->rounds_until_other_(300, results), 2);
}

class WiFiMissingFallbackTest : public WiFiRetryPhaseTest, public ::testing::WithParamInterface<int8_t> {};

// A refuses, B accepts, and the last-resort network C is out of range, so it is tried as hidden every round
TEST_P(WiFiMissingFallbackTest, MissingFallbackDoesNotClearTheOtherPenalties) {
  this->add_preferred_and_other_(100);
  WiFiAP fallback = make_ap("backup");
  fallback.set_bssid(BSSID_C);
  fallback.set_priority(GetParam());
  this->add_network_(fallback);

  EXPECT_EQ(this->rounds_until_other_(20), 2);
}

INSTANTIATE_TEST_SUITE_P(Priorities, WiFiMissingFallbackTest, ::testing::Values(-128, -127, -100));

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
