#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <span>
#include <string>

#include "esphome/components/wifi/wifi_component.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/string_ref.h"
#include "host_hooks.h"

namespace esphome::wifi::testing {
namespace {

constexpr bssid_t BSSID_A = {0x02, 0x00, 0x00, 0x00, 0x00, 0x0A};
constexpr bssid_t NO_BSSID = {};
constexpr int LOOPS_PER_STEP = 3;

std::string ip_str(const network::IPAddress &ip) {
  char buf[network::IP_ADDRESS_BUFFER_SIZE];
  return ip.str_to(buf);
}

/// What one subscriber saw, the same for the callback and the deprecated listener.
struct Received {
  WiFiComponent *wifi{nullptr};
  int connect_states{0};
  std::string ssid;
  bssid_t bssid{};
  bool connected_when_notified{false};
  int ip_states{0};
  std::string ip;
  std::string dns1;
  std::string dns2;
  int scans{0};
  size_t scan_size{0};
  std::string scan_ssid;
  bssid_t scan_bssid{};
  int power_saves{0};
  WiFiPowerSaveMode power_save{WIFI_POWER_SAVE_NONE};

  void connect_state(StringRef new_ssid, std::span<const uint8_t, 6> new_bssid) {
    this->connect_states++;
    this->ssid = std::string(new_ssid.c_str(), new_ssid.size());
    std::copy(new_bssid.begin(), new_bssid.end(), this->bssid.begin());
    this->connected_when_notified = this->wifi->is_connected();
  }
  void ip_state(const network::IPAddresses &ips, const network::IPAddress &new_dns1,
                const network::IPAddress &new_dns2) {
    this->ip_states++;
    this->ip = ip_str(ips[0]);
    this->dns1 = ip_str(new_dns1);
    this->dns2 = ip_str(new_dns2);
  }
  void scan_results(const wifi_scan_vector_t<WiFiScanResult> &results) {
    this->scans++;
    this->scan_size = results.size();
    if (results.empty())
      return;
    this->scan_ssid = std::string(results[0].get_ssid().c_str(), results[0].get_ssid().size());
    this->scan_bssid = results[0].get_bssid();
  }
  void power_save_mode(WiFiPowerSaveMode mode) {
    this->power_saves++;
    this->power_save = mode;
  }
};

/// Subscribes with add_*_callback(bind_method<...>(this)).
class CallbackSubscriber {
 public:
  explicit CallbackSubscriber(WiFiComponent *wifi) {
    this->got.wifi = wifi;
    wifi->add_connect_state_callback(bind_method<&CallbackSubscriber::on_connect_state_>(this));
    wifi->add_ip_state_callback(bind_method<&CallbackSubscriber::on_ip_state_>(this));
    wifi->add_scan_results_callback(bind_method<&CallbackSubscriber::on_scan_results_>(this));
    wifi->add_power_save_callback(bind_method<&CallbackSubscriber::on_power_save_>(this));
  }
  Received got;

 protected:
  void on_connect_state_(StringRef ssid, std::span<const uint8_t, 6> bssid) { this->got.connect_state(ssid, bssid); }
  void on_ip_state_(const network::IPAddresses &ips, const network::IPAddress &dns1, const network::IPAddress &dns2) {
    this->got.ip_state(ips, dns1, dns2);
  }
  void on_scan_results_(const wifi_scan_vector_t<WiFiScanResult> &results) { this->got.scan_results(results); }
  void on_power_save_(WiFiPowerSaveMode mode) { this->got.power_save_mode(mode); }
};

/// Subscribes through the deprecated add_*_listener() wrappers.
class LegacyListener final : public WiFiConnectStateListener,
                             public WiFiIPStateListener,
                             public WiFiScanResultsListener,
                             public WiFiPowerSaveListener {
 public:
  explicit LegacyListener(WiFiComponent *wifi) {
    this->got.wifi = wifi;
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
    wifi->add_connect_state_listener(this);
    wifi->add_ip_state_listener(this);
    wifi->add_scan_results_listener(this);
    wifi->add_power_save_listener(this);
#pragma GCC diagnostic pop
  }
  void on_wifi_connect_state(StringRef ssid, std::span<const uint8_t, 6> bssid) override {
    this->got.connect_state(ssid, bssid);
  }
  void on_ip_state(const network::IPAddresses &ips, const network::IPAddress &dns1,
                   const network::IPAddress &dns2) override {
    this->got.ip_state(ips, dns1, dns2);
  }
  void on_wifi_scan_results(const wifi_scan_vector_t<WiFiScanResult> &results) override {
    this->got.scan_results(results);
  }
  void on_wifi_power_save(WiFiPowerSaveMode mode) override { this->got.power_save_mode(mode); }
  Received got;
};

class WiFiStateCallbacksTest : public ::testing::Test {
 protected:
  void SetUp() override {
    host_hooks = HostHooks{};
    // A clock jump would otherwise reboot, which exits the host binary
    this->wifi_.set_reboot_timeout(0);
  }
  void TearDown() override { global_wifi_component = this->previous_global_; }

  void loop_() {
    for (int i = 0; i < LOOPS_PER_STEP; i++) {
      // loop() compares against the cached loop time, so keep it in step with millis()
      LoopBlockingGuard clock{nullptr, nullptr, millis()};
      this->wifi_.loop();
    }
  }

  /// Scans for "home" on BSSID_A and starts joining it; the driver has not connected yet.
  void start_joining_() {
    this->wifi_.add_sta(make_ap("home"));
    host_hooks.scan_results = {make_result("home", BSSID_A)};
    this->wifi_.start_scanning();
    this->wifi_.check_scanning_finished(millis());
    ASSERT_EQ(host_hooks.connects, 1);
  }

  /// Joins "home" and lets loop() see the driver's connected event.
  void connect_() {
    this->start_joining_();
    host_hooks.bssid = BSSID_A;
    host_hooks.sta_connected_event = true;
    host_hooks.connect_status = WiFiSTAConnectStatus::CONNECTED;
    this->loop_();
    ASSERT_TRUE(this->wifi_.is_connected());
  }

  WiFiComponent *previous_global_{global_wifi_component};
  WiFiComponent wifi_;
  CallbackSubscriber callback_{&this->wifi_};
  LegacyListener listener_{&this->wifi_};
};

TEST_F(WiFiStateCallbacksTest, ConnectWaitsForTheStateMachine) {
  this->start_joining_();
  host_hooks.bssid = BSSID_A;
  host_hooks.sta_connected_event = true;
  host_hooks.connect_status = WiFiSTAConnectStatus::CONNECTING;
  this->loop_();

  // The driver event only marks it pending until the state machine reaches STA_CONNECTED
  EXPECT_EQ(host_hooks.connects, 1);
  EXPECT_EQ(this->callback_.got.connect_states, 0);
  EXPECT_EQ(this->listener_.got.connect_states, 0);

  host_hooks.connect_status = WiFiSTAConnectStatus::CONNECTED;
  this->loop_();
  ASSERT_TRUE(this->wifi_.is_connected());

  for (const Received *got : {&this->callback_.got, &this->listener_.got}) {
    EXPECT_EQ(got->connect_states, 1);
    EXPECT_EQ(got->ssid, "home");
    EXPECT_EQ(got->bssid, BSSID_A);
    EXPECT_TRUE(got->connected_when_notified);
  }

  this->loop_();

  EXPECT_EQ(this->callback_.got.connect_states, 1);
  EXPECT_EQ(this->listener_.got.connect_states, 1);
}

TEST_F(WiFiStateCallbacksTest, DisconnectSendsAnEmptySsid) {
  this->connect_();

  host_hooks.sta_disconnected_event = true;
  host_hooks.connect_status = WiFiSTAConnectStatus::IDLE;
  host_hooks.events_processed = true;
  this->loop_();
  ASSERT_FALSE(this->wifi_.is_connected());

  for (const Received *got : {&this->callback_.got, &this->listener_.got}) {
    EXPECT_EQ(got->connect_states, 2);
    EXPECT_EQ(got->ssid, "");
    EXPECT_EQ(got->bssid, NO_BSSID);
    EXPECT_FALSE(got->connected_when_notified);
  }
}

TEST_F(WiFiStateCallbacksTest, DisableSendsAnEmptySsidAtOnce) {
  this->connect_();

  // The driver has not reported the disconnect yet
  this->wifi_.disable();

  for (const Received *got : {&this->callback_.got, &this->listener_.got}) {
    EXPECT_EQ(got->connect_states, 2);
    EXPECT_EQ(got->ssid, "");
    EXPECT_FALSE(got->connected_when_notified);
  }
}

TEST_F(WiFiStateCallbacksTest, DisableWhileJoiningSendsAnEmptySsid) {
  // Not associated, so the driver posts no disconnect event; ESP-NOW relies on this one
  this->start_joining_();
  this->wifi_.disable();

  for (const Received *got : {&this->callback_.got, &this->listener_.got}) {
    EXPECT_EQ(got->connect_states, 1);
    EXPECT_EQ(got->ssid, "");
    EXPECT_FALSE(got->connected_when_notified);
  }
}

TEST_F(WiFiStateCallbacksTest, GotIPSendsTheAddresses) {
  this->connect_();
  EXPECT_EQ(this->callback_.got.ip_states, 0);
  EXPECT_EQ(this->listener_.got.ip_states, 0);

  host_hooks.ip_addresses[0] = network::IPAddress(192, 168, 1, 50);
  host_hooks.dns[0] = network::IPAddress(192, 168, 1, 1);
  host_hooks.dns[1] = network::IPAddress(9, 9, 9, 9);
  host_hooks.got_ip_event = true;
  this->loop_();

  for (const Received *got : {&this->callback_.got, &this->listener_.got}) {
    EXPECT_EQ(got->ip_states, 1);
    EXPECT_EQ(got->ip, "192.168.1.50");
    EXPECT_EQ(got->dns1, "192.168.1.1");
    EXPECT_EQ(got->dns2, "9.9.9.9");
  }
}

TEST_F(WiFiStateCallbacksTest, ScanSendsTheResults) {
  this->start_joining_();

  for (const Received *got : {&this->callback_.got, &this->listener_.got}) {
    EXPECT_EQ(got->scans, 1);
    EXPECT_EQ(got->scan_size, 1U);
    EXPECT_EQ(got->scan_ssid, "home");
    EXPECT_EQ(got->scan_bssid, BSSID_A);
  }
}

TEST_F(WiFiStateCallbacksTest, FullScanResultsAreFreedOnConnect) {
  this->wifi_.set_full_scan_results(true);
  this->start_joining_();
  EXPECT_EQ(host_hooks.scan_filter, "");
  EXPECT_FALSE(this->wifi_.get_scan_result().empty());

  host_hooks.connect_status = WiFiSTAConnectStatus::CONNECTED;
  this->loop_();

  ASSERT_TRUE(this->wifi_.is_connected());
  EXPECT_TRUE(this->wifi_.get_scan_result().empty());
  // clear() alone would keep the heap block
  EXPECT_EQ(this->wifi_.get_scan_result().capacity(), 0U);
}

TEST_F(WiFiStateCallbacksTest, KeptScanResultsStayAfterConnect) {
  this->wifi_.set_keep_scan_results(true);
  this->start_joining_();
  EXPECT_EQ(host_hooks.scan_filter, "");

  host_hooks.connect_status = WiFiSTAConnectStatus::CONNECTED;
  this->loop_();

  ASSERT_TRUE(this->wifi_.is_connected());
  EXPECT_EQ(this->wifi_.get_scan_result().size(), 1U);
}

TEST_F(WiFiStateCallbacksTest, RefusedScanAndPendingRetryDoNotSendResults) {
  this->wifi_.add_sta(make_ap("home"));
  host_hooks.scan_results = {make_result("home", BSSID_A)};
  host_hooks.scan_start_ok = false;
  this->wifi_.start_scanning();
  EXPECT_EQ(this->callback_.got.scans, 0);
  EXPECT_EQ(this->listener_.got.scans, 0);

  host_hooks.scan_start_ok = true;
  host_hooks.scan_finishes = false;
  this->wifi_.check_scanning_finished(millis() + 500);
  ASSERT_EQ(host_hooks.scans, 2);
  EXPECT_EQ(this->callback_.got.scans, 0);
  EXPECT_EQ(this->listener_.got.scans, 0);
}

TEST_F(WiFiStateCallbacksTest, AppliedPowerSaveSendsTheMode) {
  this->wifi_.set_power_save_mode(WIFI_POWER_SAVE_HIGH);
  this->wifi_.add_sta(make_ap("home"));
  this->wifi_.start();
  ASSERT_EQ(host_hooks.power_save_applies, 1);

  for (const Received *got : {&this->callback_.got, &this->listener_.got}) {
    EXPECT_EQ(got->power_saves, 1);
    EXPECT_EQ(got->power_save, WIFI_POWER_SAVE_HIGH);
  }
}

}  // namespace
}  // namespace esphome::wifi::testing
