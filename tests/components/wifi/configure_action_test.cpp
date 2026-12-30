#include <gtest/gtest.h>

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

constexpr bssid_t BSSID_B = {0x02, 0x00, 0x00, 0x00, 0x00, 0x0B};
constexpr uint32_t CONFIGURE_TIMEOUT_MS = 30;

struct SaveCase {
  const char *name;
  bool save;
  bool saved_before;
  bool new_network_works;
  /// What the next boot loads, "" for the networks of the configuration.
  const char *saved_after;
};

/// Two networks from the configuration, both out of reach, and wifi.configure for a third one.
class WiFiConfigureSaveTest : public ::testing::TestWithParam<SaveCase> {
 protected:
  void SetUp() override {
    host_hooks = HostHooks{};
    this->start(this->wifi_);
  }
  void TearDown() override {
    // save_wifi_sta() writes the preferences file, which a later run would load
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

  WiFiComponent *previous_global_{global_wifi_component};
  WiFiComponent wifi_;
};

TEST_P(WiFiConfigureSaveTest, OnlyAWorkingNetworkIsSaved) {
  const SaveCase &param = GetParam();
  if (param.saved_before)
    this->wifi_.save_wifi_sta("saved", "password1");

  WiFiConfigureAction<> action;
  action.set_ssid("new");
  action.set_password("password2");
  action.set_save(param.save ? []() { return true; } : []() { return false; });
  action.set_connection_timeout([]() -> uint32_t { return CONFIGURE_TIMEOUT_MS; });
  action.play();
  // Tried in place of the others, also when a network is saved
  ASSERT_EQ(this->wifi_.get_networks().size(), 1u);
  EXPECT_EQ(this->wifi_.get_networks()[0].get_ssid(), "new");

  if (param.new_network_works) {
    host_hooks.scan_results = {make_result("new", BSSID_B)};
    host_hooks.connect_status = WiFiSTAConnectStatus::CONNECTED;
    this->wifi_.start_scanning();
    this->wifi_.check_scanning_finished(millis());
    this->wifi_.check_connecting_finished(millis());
    ASSERT_TRUE(this->wifi_.is_connected());
    action.loop();
  } else {
    delay(CONFIGURE_TIMEOUT_MS + 5);
    App.scheduler.call(millis());
    // Every network from before is back
    ASSERT_EQ(this->wifi_.get_networks().size(), param.saved_before ? 1u : 2u);
    EXPECT_EQ(this->wifi_.get_networks()[0].get_ssid(), param.saved_before ? "saved" : "first");
  }

  WiFiComponent rebooted;
  this->start(rebooted);
  EXPECT_EQ(rebooted.get_networks()[0].get_ssid(), *param.saved_after != '\0' ? param.saved_after : "first");
}

INSTANTIATE_TEST_SUITE_P(Save, WiFiConfigureSaveTest,
                         ::testing::Values(SaveCase{"SaveWorks", true, false, true, "new"},
                                           SaveCase{"SaveOverSaved", true, true, true, "new"},
                                           SaveCase{"SaveFails", true, false, false, ""},
                                           SaveCase{"SaveFailsOverSaved", true, true, false, "saved"},
                                           SaveCase{"NoSaveWorks", false, false, true, ""},
                                           SaveCase{"NoSaveWorksOverSaved", false, true, true, "saved"},
                                           SaveCase{"NoSaveFails", false, false, false, ""},
                                           SaveCase{"NoSaveFailsOverSaved", false, true, false, "saved"}),
                         [](const ::testing::TestParamInfo<SaveCase> &info) { return info.param.name; });

}  // namespace
}  // namespace esphome::wifi::testing
