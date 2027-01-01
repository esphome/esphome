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
  std::vector<std::string> strings;
  unsigned sent;
  unsigned found;
};

Built build(const std::vector<Entry> &results, uint16_t mtu = LARGE_MTU) {
  std::array<uint8_t, improv::RPC_RESPONSE_MAX_SIZE> buf{};
  const auto list = build_wifi_network_list(results, mtu, buf);
  Built built{{list.response.begin(), list.response.end()}, {}, list.sent, list.found};
  const auto &response = built.response;
  EXPECT_LE(response.size(), static_cast<size_t>(mtu - 3));
  EXPECT_EQ(response[0], improv::GET_WIFI_NETWORKS);
  EXPECT_EQ(response[1], response.size() - 3);
  uint8_t checksum = 0;
  for (size_t i = 0; i + 1 < response.size(); i++)
    checksum += response[i];
  EXPECT_EQ(response.back(), checksum);
  for (size_t i = 2; i + 1 < response.size(); i += 1 + response[i])
    built.strings.emplace_back(response.begin() + i + 1, response.begin() + i + 1 + response[i]);
  return built;
}

using Strings = std::vector<std::string>;

}  // namespace

TEST(ImprovBLEWiFiNetworkList, NoResultsIsAnEmptyResponse) {
  EXPECT_EQ(build({}, DEFAULT_MTU).response, (std::vector<uint8_t>{0x04, 0x00, 0x04}));
}

TEST(ImprovBLEWiFiNetworkList, EachNetworkIsThreeStrings) {
  EXPECT_EQ(build({{"Home", -60}, {"Cafe", -70, false}}).strings,
            (Strings{"Home", "-60", "WPA2", "Cafe", "-70", "NO"}));
}

TEST(ImprovBLEWiFiNetworkList, StrongestFirstAndTiesKeepScanOrder) {
  EXPECT_EQ(
      build({{"C", -80}, {"A", -50}, {"D", -80}, {"B", -128}, {"E", -5}}).strings,
      (Strings{"E", "-5", "WPA2", "A", "-50", "WPA2", "C", "-80", "WPA2", "D", "-80", "WPA2", "B", "-128", "WPA2"}));
}

TEST(ImprovBLEWiFiNetworkList, OneEntryPerSsid) {
  const auto built = build({{"Home", -70}, {"Home", -40, false}, {"Home", -40}});
  EXPECT_EQ(built.strings, (Strings{"Home", "-40", "WPA2"}));
  EXPECT_EQ(built.found, 1u);
}

TEST(ImprovBLEWiFiNetworkList, HiddenAndUnnamedNetworksAreLeftOut) {
  const auto built = build({{"Hidden", -30, true, true}, {"", -40}, {"Home", -50}});
  EXPECT_EQ(built.strings, (Strings{"Home", "-50", "WPA2"}));
  EXPECT_EQ(built.found, 1u);
}

TEST(ImprovBLEWiFiNetworkList, FillsTheNotificationExactly) {
  // 23 - 3 for the notification, 3 for the response, 3 lengths, "-60" and "WPA2" leave 7 bytes for the name
  EXPECT_EQ(build({{"1234567", -60}}, DEFAULT_MTU).response.size(), 20u);
  const auto built = build({{"12345678", -60}}, DEFAULT_MTU);
  EXPECT_EQ(built.response, (std::vector<uint8_t>{0x04, 0x00, 0x04}));
  EXPECT_EQ(built.sent, 0u);
  EXPECT_EQ(built.found, 1u);
}

TEST(ImprovBLEWiFiNetworkList, LongNameDoesNotHideShorterOnes) {
  const auto built = build({{"A network with a long name", -30}, {"Home", -60}}, DEFAULT_MTU);
  EXPECT_EQ(built.strings, (Strings{"Home", "-60", "WPA2"}));
  EXPECT_EQ(built.sent, 1u);
  EXPECT_EQ(built.found, 2u);
}

TEST(ImprovBLEWiFiNetworkList, CrowdedScanFitsOneResponse) {
  std::vector<Entry> results;
  for (int i = 0; i < 60; i++) {
    const char digits[] = {static_cast<char>('0' + i / 10), static_cast<char>('0' + i % 10)};
    results.push_back({"Network number " + std::string(digits, 2), static_cast<int8_t>(-90 + i)});
  }
  // At the default MTU no name this long fits, which FillsTheNotificationExactly covers
  for (uint16_t mtu : {uint16_t{100}, uint16_t{185}, uint16_t{261}, LARGE_MTU}) {
    const auto built = build(results, mtu);
    EXPECT_EQ(built.found, 60u);
    EXPECT_EQ(built.strings.size(), built.sent * 3);
    EXPECT_EQ(built.strings[0], "Network number 59");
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

TEST(ImprovBLEWiFiListRequest, ResultsAreReusedUntilTheyAge) {
  WiFiListRequest request;
  EXPECT_FALSE(request.on_results(1000, true));
  EXPECT_EQ(request.on_request(1000 + SCAN_MAX_AGE_MS - 1, true, true, false),
            WiFiListAction::WIFI_LIST_ACTION_SEND_RESULTS);
  EXPECT_EQ(request.on_request(1000 + SCAN_MAX_AGE_MS, true, true, false), WiFiListAction::WIFI_LIST_ACTION_START_SCAN);
}

TEST(ImprovBLEWiFiListRequest, AgeSurvivesTheMillisRollover) {
  WiFiListRequest request;
  request.on_results(UINT32_MAX - 1000, true);
  EXPECT_EQ(request.on_request(1000, true, true, false), WiFiListAction::WIFI_LIST_ACTION_SEND_RESULTS);
  EXPECT_EQ(request.on_request(SCAN_MAX_AGE_MS, true, true, false), WiFiListAction::WIFI_LIST_ACTION_START_SCAN);
}

TEST(ImprovBLEWiFiListRequest, WithoutAScanOlderResultsAreAcceptedForAWhile) {
  WiFiListRequest request;
  EXPECT_EQ(request.on_request(500, true, false, false), WiFiListAction::WIFI_LIST_ACTION_SEND_EMPTY);
  request.on_results(1000, true);
  EXPECT_EQ(request.on_request(1000 + SCAN_MAX_AGE_NO_SCAN_MS - 1, true, false, false),
            WiFiListAction::WIFI_LIST_ACTION_SEND_RESULTS);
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
  EXPECT_FALSE(request.should_prescan(1000, false, false));
  EXPECT_TRUE(request.should_prescan(1000, false, true));
  request.on_scan_started();
  EXPECT_FALSE(request.should_prescan(1500, false, true));
  // Nobody asked yet, so the end of the prescan sends nothing
  EXPECT_FALSE(request.on_results(4000, true));
  EXPECT_FALSE(request.should_prescan(5000, true, true));
  EXPECT_TRUE(request.should_prescan(4000 + SCAN_MAX_AGE_MS, true, true));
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
  bool can_scan;
  std::vector<WatchStep> steps;
};

}  // namespace

// With a network stored no scan can be started, but the scan wifi runs to reconnect answers the client
TEST(ImprovBLEWiFiListRequest, RequestWaitsForTheScanWiFiRuns) {
  const std::vector<WatchCase> cases = {
      {"complete scan answers", false, {{complete_results, true, false}}},
      {"filtered scan waits for the full one",
       false,
       {{filtered_results, false, true}, {complete_results, true, false}}},
      {"no full scan sends an empty list", false, {{filtered_results, false, true}, {scan_timeout, true, false}}},
      {"silent scan sends an empty list", false, {{scan_timeout, true, false}}},
      {"wifi's scan is used before starting one", true, {{complete_results, true, false}}},
  };
  for (const auto &c : cases) {
    SCOPED_TRACE(c.name);
    WiFiListRequest request;
    EXPECT_EQ(request.on_request(1000, false, c.can_scan, true), WiFiListAction::WIFI_LIST_ACTION_WATCH_SCAN);
    request.on_scan_started();
    EXPECT_EQ(request.on_request(1500, false, c.can_scan, true), WiFiListAction::WIFI_LIST_ACTION_WAIT);
    for (const auto &step : c.steps) {
      EXPECT_EQ(step.event(request), step.replies);
      EXPECT_EQ(request.is_scanning(), step.still_watching);
    }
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
