#include <gtest/gtest.h>

#include <tuple>

#include "esphome/components/wifi/automation.h"
#include "esphome/components/wifi/wifi_component.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/preferences.h"
#include "host_hooks.h"

namespace esphome::wifi::testing {
namespace {

constexpr bssid_t BSSID_A = {0x02, 0x00, 0x00, 0x00, 0x00, 0x0A};

int connects_reported = 0;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
int errors_reported = 0;    // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

struct ConfigureCase {
  const char *name;
  WiFiSTAConnectStatus status;
  /// Whether wifi.configure for the same network has to join again, with the new password.
  bool joins;
};

class WiFiConfigureSameNetworkTest : public ::testing::TestWithParam<ConfigureCase> {
 protected:
  void SetUp() override {
    host_hooks = HostHooks{};
    connects_reported = 0;
  }
  void TearDown() override { global_wifi_component = this->previous_global_; }

  WiFiComponent *previous_global_{global_wifi_component};
  WiFiComponent wifi_;
};

TEST_P(WiFiConfigureSameNetworkTest, OnlyAWorkingConnectionIsKept) {
  const ConfigureCase &param = GetParam();
  this->wifi_.add_sta(make_ap("home"));
  host_hooks.scan_results = {make_result("home", BSSID_A)};
  this->wifi_.start_scanning();
  this->wifi_.check_scanning_finished(millis());
  ASSERT_EQ(host_hooks.connects, 1);
  host_hooks.connect_status = param.status;
  this->wifi_.check_connecting_finished(millis());
  ASSERT_EQ(this->wifi_.is_connected(), !param.joins);

  WiFiConfigureAction<> action;
  action.set_ssid("home");
  action.set_password("password2");
  action.set_save([]() { return false; });
  action.set_connection_timeout([]() -> uint32_t { return 30000; });
  action.set_on_connect([]() { connects_reported++; });
  action.play();

  EXPECT_EQ(this->wifi_.get_sta().get_password(), param.joins ? "password2" : "password1");
  EXPECT_EQ(connects_reported, param.joins ? 0 : 1);
}

INSTANTIATE_TEST_SUITE_P(Status, WiFiConfigureSameNetworkTest,
                         ::testing::Values(ConfigureCase{"Connected", WiFiSTAConnectStatus::CONNECTED, false},
                                           ConfigureCase{"WrongPassword", WiFiSTAConnectStatus::ERROR_CONNECT_FAILED,
                                                         true}),
                         [](const ::testing::TestParamInfo<ConfigureCase> &info) { return info.param.name; });

constexpr uint32_t CONFIGURE_TIMEOUT_MS = 30;

/// Two networks from the configuration, both out of reach.
class WiFiConfigureSaveTest : public ::testing::TestWithParam<std::tuple<bool, bool, bool>> {
 protected:
  void SetUp() override {
    host_hooks = HostHooks{};
    connects_reported = 0;
    errors_reported = 0;
    start(this->wifi_);
  }
  void TearDown() override {
    // A saved network is in the preferences file, which a later run would load
    global_preferences->reset();
    global_preferences->sync();
    global_wifi_component = this->previous_global_;
  }

  static void start(WiFiComponent &wifi) {
    wifi.add_sta(make_ap("first"));
    wifi.add_sta(make_ap("second"));
    wifi.set_reboot_timeout(0);
    wifi.setup();
  }
  void configure(const char *ssid, bool save) {
    this->action_.set_ssid(ssid);
    this->action_.set_password("password2");
    this->action_.set_save(save ? []() { return true; } : []() { return false; });
    this->action_.set_connection_timeout([]() -> uint32_t { return CONFIGURE_TIMEOUT_MS; });
    this->action_.set_on_connect([]() { connects_reported++; });
    this->action_.set_on_error([]() { errors_reported++; });
    this->action_.play();
  }
  void connect(const char *ssid) {
    host_hooks.scan_results = {make_result(ssid, BSSID_A)};
    host_hooks.connect_status = WiFiSTAConnectStatus::CONNECTED;
    this->wifi_.start_scanning();
    this->wifi_.check_scanning_finished(millis());
    this->wifi_.check_connecting_finished(millis());
    ASSERT_TRUE(this->wifi_.is_connected());
    this->action_.loop();
  }
  static void time_out() {
    delay(CONFIGURE_TIMEOUT_MS + 5);
    App.scheduler.call(millis());
  }

  WiFiComponent *previous_global_{global_wifi_component};
  WiFiComponent wifi_;
  WiFiConfigureAction<> action_;
};

TEST_P(WiFiConfigureSaveTest, OnlyAWorkingNetworkIsSaved) {
  const auto [save, saved_before, works] = GetParam();
  const char *before = saved_before ? "saved" : "first";
  if (saved_before)
    this->wifi_.save_wifi_sta("saved", "password1");

  this->configure("new", save);
  // Tried in place of the others, also when a network is saved
  ASSERT_EQ(this->wifi_.get_networks().size(), 1u);
  EXPECT_EQ(this->wifi_.get_networks()[0].get_ssid(), "new");

  if (works) {
    this->connect("new");
    EXPECT_EQ(connects_reported, 1);
  } else {
    time_out();
    // Every network from before is back
    ASSERT_EQ(this->wifi_.get_networks().size(), saved_before ? 1u : 2u);
    EXPECT_EQ(this->wifi_.get_networks()[0].get_ssid(), before);
  }

  WiFiComponent rebooted;
  start(rebooted);
  EXPECT_EQ(rebooted.get_networks()[0].get_ssid(), save && works ? "new" : before);
}

// The device joins the same network again with the old password, which is no success for the new one.
TEST_F(WiFiConfigureSaveTest, WrongPasswordForAConfiguredNetworkIsNotSaved) {
  this->configure("second", true);
  time_out();
  this->connect("second");
  EXPECT_EQ(connects_reported, 0);
  EXPECT_EQ(errors_reported, 1);

  WiFiComponent rebooted;
  start(rebooted);
  EXPECT_EQ(rebooted.get_networks().size(), 2u);
}

TEST_F(WiFiConfigureSaveTest, SavedEmptyNameIsIgnored) {
  this->wifi_.save_wifi_sta("", "");
  WiFiComponent rebooted;
  start(rebooted);
  ASSERT_EQ(rebooted.get_networks().size(), 2u);
  EXPECT_EQ(rebooted.get_networks()[0].get_ssid(), "first");
}

INSTANTIATE_TEST_SUITE_P(Save, WiFiConfigureSaveTest,
                         ::testing::Combine(::testing::Bool(), ::testing::Bool(), ::testing::Bool()));

}  // namespace
}  // namespace esphome::wifi::testing
