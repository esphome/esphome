#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "esphome/components/improv_ble/wifi_network_list.h"

namespace esphome::improv_ble::testing {

namespace {

constexpr uint16_t DEFAULT_MTU = 23;
constexpr uint16_t LARGE_MTU = 517;

// Stand-in for WiFiScanResult, which needs a platform with Wi-Fi.
struct Entry {
  std::string ssid;
  int8_t rssi;
  bool with_auth{true};
  bool is_hidden{false};

  bool ssid_equals(const Entry &other) const { return this->ssid == other.ssid; }
  const std::string &get_ssid() const { return this->ssid; }
  int8_t get_rssi() const { return this->rssi; }
  bool get_with_auth() const { return this->with_auth; }
  // wifi marks a network without a name as hidden
  bool get_is_hidden() const { return this->is_hidden || this->ssid.empty(); }
};

struct Built {
  std::vector<uint8_t> response;
  unsigned sent;
  unsigned found;
};

Built build(const std::vector<Entry> &results, uint16_t mtu = LARGE_MTU) {
  std::array<uint8_t, improv::RPC_RESPONSE_MAX_SIZE> buf{};
  const auto list = build_wifi_network_list(results, mtu, buf);
  EXPECT_LE(list.response.size(), static_cast<size_t>(mtu - 3));
  return {{list.response.begin(), list.response.end()}, list.sent, list.found};
}

/// The response the Improv library builds for these strings.
std::vector<uint8_t> response(const std::vector<std::string> &strings) {
  return improv::build_rpc_response(improv::GET_WIFI_NETWORKS, strings, true);
}

}  // namespace

TEST(ImprovBLEWiFiNetworkList, NoResultsIsAnEmptyResponse) {
  EXPECT_EQ(build({}, DEFAULT_MTU).response, (std::vector<uint8_t>{0x04, 0x00, 0x04}));
}

TEST(ImprovBLEWiFiNetworkList, EachNetworkIsThreeStrings) {
  EXPECT_EQ(build({{"Home", -60}, {"Cafe", -70, false}}).response,
            response({"Home", "-60", "WPA2", "Cafe", "-70", "NO"}));
}

TEST(ImprovBLEWiFiNetworkList, StrongestFirstAndTiesKeepScanOrder) {
  EXPECT_EQ(
      build({{"C", -80}, {"A", -50}, {"D", -80}, {"B", -128}, {"E", -5}}).response,
      response({"E", "-5", "WPA2", "A", "-50", "WPA2", "C", "-80", "WPA2", "D", "-80", "WPA2", "B", "-128", "WPA2"}));
}

TEST(ImprovBLEWiFiNetworkList, OneEntryPerSsid) {
  const auto built = build({{"Home", -70}, {"Home", -40, false}, {"Home", -40}});
  EXPECT_EQ(built.response, response({"Home", "-40", "WPA2"}));
  EXPECT_EQ(built.found, 1u);
}

TEST(ImprovBLEWiFiNetworkList, HiddenAndUnnamedNetworksAreLeftOut) {
  const auto built = build({{"Hidden", -30, true, true}, {"", -40}, {"Home", -50}});
  EXPECT_EQ(built.response, response({"Home", "-50", "WPA2"}));
  EXPECT_EQ(built.found, 1u);
}

TEST(ImprovBLEWiFiNetworkList, FillsTheNotificationExactly) {
  // 23 - 3 for the notification, 3 for the response, 3 lengths, "-60" and "WPA2" leave 7 bytes for the name
  EXPECT_EQ(build({{"1234567", -60}}, DEFAULT_MTU).response.size(), 20u);
  const auto built = build({{"12345678", -60}}, DEFAULT_MTU);
  EXPECT_EQ(built.response, response({}));
  EXPECT_EQ(built.sent, 0u);
  EXPECT_EQ(built.found, 1u);
}

TEST(ImprovBLEWiFiNetworkList, LongNameDoesNotHideShorterOnes) {
  const auto built = build({{"A network with a long name", -30}, {"Home", -60}}, DEFAULT_MTU);
  EXPECT_EQ(built.response, response({"Home", "-60", "WPA2"}));
  EXPECT_EQ(built.sent, 1u);
  EXPECT_EQ(built.found, 2u);
}

TEST(ImprovBLEWiFiNetworkList, CrowdedScanFitsOneResponse) {
  auto digits = [](int n) { return std::string{static_cast<char>('0' + n / 10), static_cast<char>('0' + n % 10)}; };
  std::vector<Entry> results;
  results.reserve(60);
  for (int i = 0; i < 60; i++)
    results.push_back({"Network number " + digits(i), static_cast<int8_t>(-90 + i)});
  // Strongest first, so a response holds the first `sent` of these
  std::vector<std::string> strongest;
  strongest.reserve(60 * 3);
  for (int i = 59; i >= 0; i--)
    strongest.insert(strongest.end(), {"Network number " + digits(i), "-" + digits(90 - i), "WPA2"});
  // At the default MTU no name this long fits, which FillsTheNotificationExactly covers
  for (uint16_t mtu : {uint16_t{100}, uint16_t{185}, uint16_t{261}, LARGE_MTU}) {
    SCOPED_TRACE(mtu);
    const auto built = build(results, mtu);
    EXPECT_EQ(built.found, 60u);
    EXPECT_GT(built.sent, 0u);
    EXPECT_EQ(built.response, response({strongest.begin(), strongest.begin() + built.sent * 3}));
  }
  // 27 bytes each in the 255 a response can hold
  EXPECT_EQ(build(results).sent, 9u);
}

TEST(ImprovBLEWiFiListRequest, FirstRequestScansAndTheResultsAnswerIt) {
  WiFiListRequest request;
  EXPECT_EQ(request.on_request(1000, false, true, false), WiFiListAction::WIFI_LIST_ACTION_START_SCAN);
  request.on_scan_started();
  EXPECT_EQ(request.on_request(1500, false, true, false), WiFiListAction::WIFI_LIST_ACTION_WAIT);
  EXPECT_TRUE(request.on_results(4000, true));
  EXPECT_FALSE(request.on_results(5000, true));
}

namespace {

struct AgeCase {
  const char *name;
  uint32_t results_at;
  bool can_scan;
  uint32_t max_age;
  WiFiListAction aged;
};

}  // namespace

// Results are sent until they reach the age limit, which is longer while no scan can be started
TEST(ImprovBLEWiFiListRequest, ResultsAreSentUntilTheyAge) {
  const std::vector<AgeCase> cases = {
      {"a new scan replaces them", 1000, true, SCAN_MAX_AGE_MS, WiFiListAction::WIFI_LIST_ACTION_START_SCAN},
      {"across the millis rollover", UINT32_MAX - 1000, true, SCAN_MAX_AGE_MS,
       WiFiListAction::WIFI_LIST_ACTION_START_SCAN},
      {"without a scan", 1000, false, SCAN_MAX_AGE_NO_SCAN_MS, WiFiListAction::WIFI_LIST_ACTION_SEND_EMPTY},
  };
  for (const auto &c : cases) {
    SCOPED_TRACE(c.name);
    WiFiListRequest request;
    EXPECT_FALSE(request.on_results(c.results_at, true));
    EXPECT_EQ(request.on_request(c.results_at + c.max_age - 1, true, c.can_scan, false),
              WiFiListAction::WIFI_LIST_ACTION_SEND_RESULTS);
    EXPECT_EQ(request.on_request(c.results_at + c.max_age, true, c.can_scan, false), c.aged);
  }
}

TEST(ImprovBLEWiFiListRequest, WithoutAScanNoReplyIsLeftPending) {
  WiFiListRequest request;
  EXPECT_EQ(request.on_request(500, true, false, false), WiFiListAction::WIFI_LIST_ACTION_SEND_EMPTY);
  request.on_results(1000, true);
  EXPECT_EQ(request.on_request(1000 + SCAN_MAX_AGE_NO_SCAN_MS, true, false, false),
            WiFiListAction::WIFI_LIST_ACTION_SEND_EMPTY);
  // Neither answer leaves a reply for the next scan to send
  EXPECT_FALSE(request.on_results(200000, true));
}

TEST(ImprovBLEWiFiListRequest, ResultsWiFiFreedOrFilteredAreNotSent) {
  WiFiListRequest request;
  request.on_results(1000, true);
  EXPECT_EQ(request.on_request(2000, false, false, false), WiFiListAction::WIFI_LIST_ACTION_SEND_EMPTY);
  request.on_results(3000, false);
  EXPECT_EQ(request.on_request(4000, true, false, false), WiFiListAction::WIFI_LIST_ACTION_SEND_EMPTY);
}

// The driver refuses the scan: wifi still holds the earlier results and never reports.
TEST(ImprovBLEWiFiListRequest, RefusedScanNeverSendsTheOldResults) {
  WiFiListRequest request;
  request.on_results(1000, true);
  EXPECT_EQ(request.on_request(20000, true, true, false), WiFiListAction::WIFI_LIST_ACTION_START_SCAN);
  request.on_scan_started();
  EXPECT_TRUE(request.on_timeout());
  EXPECT_EQ(request.on_request(30001, true, true, false), WiFiListAction::WIFI_LIST_ACTION_START_SCAN);
  request.on_scan_started();
  EXPECT_TRUE(request.on_timeout());
  // Also not while no scan can be started, where the age alone would allow them
  EXPECT_EQ(request.on_request(40002, true, false, false), WiFiListAction::WIFI_LIST_ACTION_SEND_EMPTY);
}

TEST(ImprovBLEWiFiListRequest, CancelledReplyIsNotSent) {
  WiFiListRequest request;
  request.on_request(1000, false, true, false);
  request.on_scan_started();
  request.cancel_reply();
  EXPECT_FALSE(request.on_results(3000, true));

  request.on_request(20000, true, true, false);
  request.on_scan_started();
  request.cancel_reply();
  EXPECT_FALSE(request.on_timeout());
}

TEST(ImprovBLEWiFiListRequest, PrescanOnlyWhenItHelps) {
  WiFiListRequest request;
  EXPECT_EQ(request.on_prescan(1000, false, false, false), WiFiListAction::WIFI_LIST_ACTION_WAIT);
  EXPECT_EQ(request.on_prescan(1000, false, true, false), WiFiListAction::WIFI_LIST_ACTION_START_SCAN);
  request.on_scan_started();
  EXPECT_EQ(request.on_prescan(1500, false, true, false), WiFiListAction::WIFI_LIST_ACTION_WAIT);
  // Nobody asked yet, so the end of the prescan sends nothing
  EXPECT_FALSE(request.on_results(4000, true));
  EXPECT_EQ(request.on_prescan(5000, true, true, false), WiFiListAction::WIFI_LIST_ACTION_WAIT);
  EXPECT_EQ(request.on_prescan(4000 + SCAN_MAX_AGE_MS, true, true, false), WiFiListAction::WIFI_LIST_ACTION_START_SCAN);
}

// Without a stored network Improv Serial or the captive portal can be scanning; that scan is watched, not restarted
TEST(ImprovBLEWiFiListRequest, ScanAnotherComponentRunsIsWatched) {
  WiFiListRequest request;
  EXPECT_EQ(request.on_prescan(1000, false, true, true), WiFiListAction::WIFI_LIST_ACTION_WATCH_SCAN);
  EXPECT_EQ(request.on_request(1000, false, true, true), WiFiListAction::WIFI_LIST_ACTION_WATCH_SCAN);
}

// Without a stored network wifi still reports a scan the driver never ended as running after the watch timed out
TEST(ImprovBLEWiFiListRequest, TimedOutScanIsNotWatchedAgain) {
  WiFiListRequest request;
  EXPECT_EQ(request.on_request(1000, false, true, true), WiFiListAction::WIFI_LIST_ACTION_WATCH_SCAN);
  request.on_scan_started();
  EXPECT_TRUE(request.on_timeout());
  EXPECT_EQ(request.on_prescan(16000, false, true, true), WiFiListAction::WIFI_LIST_ACTION_START_SCAN);
  EXPECT_EQ(request.on_request(16000, false, true, true), WiFiListAction::WIFI_LIST_ACTION_START_SCAN);
  request.on_scan_started();
  EXPECT_TRUE(request.on_results(20000, true));
  // Results show scans end again, so a later scan is watched
  EXPECT_EQ(request.on_prescan(40000, true, true, true), WiFiListAction::WIFI_LIST_ACTION_WATCH_SCAN);
}

namespace {

bool complete_results(WiFiListRequest &request) { return request.on_results(5000, true); }
bool filtered_results(WiFiListRequest &request) { return request.on_results(5000, false); }
bool scan_timeout(WiFiListRequest &request) { return request.on_timeout(); }

struct WatchStep {
  bool (*event)(WiFiListRequest &);
  bool replies;
  bool still_watching;
};

struct WatchCase {
  const char *name;
  std::vector<WatchStep> steps;
};

}  // namespace

// With a network stored no scan can be started, but the scan wifi runs to reconnect answers the client
TEST(ImprovBLEWiFiListRequest, RequestWaitsForTheScanWiFiRuns) {
  const std::vector<WatchCase> cases = {
      {"complete scan answers", {{complete_results, true, false}}},
      {"filtered scan waits for the full one", {{filtered_results, false, true}, {complete_results, true, false}}},
      {"no full scan sends an empty list", {{filtered_results, false, true}, {scan_timeout, true, false}}},
      {"silent scan sends an empty list", {{scan_timeout, true, false}}},
  };
  for (const auto &c : cases) {
    SCOPED_TRACE(c.name);
    WiFiListRequest request;
    EXPECT_EQ(request.on_request(1000, false, false, true), WiFiListAction::WIFI_LIST_ACTION_WATCH_SCAN);
    request.on_scan_started();
    EXPECT_EQ(request.on_request(1500, false, false, true), WiFiListAction::WIFI_LIST_ACTION_WAIT);
    for (const auto &step : c.steps) {
      EXPECT_EQ(step.event(request), step.replies);
      EXPECT_EQ(request.is_scanning(), step.still_watching);
    }
    // wifi's next scan is still watched, as none can be started
    EXPECT_EQ(request.on_request(30000, false, false, true), WiFiListAction::WIFI_LIST_ACTION_WATCH_SCAN);
  }
}

// Nobody waits, so filtered results end the watch and are not offered later
TEST(ImprovBLEWiFiListRequest, FilteredResultsWithoutAClientEndTheWatch) {
  WiFiListRequest request;
  request.on_scan_started();
  EXPECT_FALSE(request.on_results(1000, false));
  EXPECT_FALSE(request.is_scanning());
  EXPECT_EQ(request.on_request(2000, true, false, false), WiFiListAction::WIFI_LIST_ACTION_SEND_EMPTY);
}

}  // namespace esphome::improv_ble::testing
