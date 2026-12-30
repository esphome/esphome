#include <gtest/gtest.h>

#include "esphome/components/wifi/automation.h"
#include "esphome/components/wifi/wifi_component.h"
#include "esphome/core/hal.h"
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

  // The new password works; this also ends the action's timeout before the action goes away
  host_hooks.connect_status = WiFiSTAConnectStatus::CONNECTED;
  this->wifi_.start_scanning();
  this->wifi_.check_scanning_finished(millis());
  this->wifi_.check_connecting_finished(millis());
  action.loop();
  EXPECT_EQ(connects_reported, 1);
}

INSTANTIATE_TEST_SUITE_P(Status, WiFiConfigureSameNetworkTest,
                         ::testing::Values(ConfigureCase{"Connected", WiFiSTAConnectStatus::CONNECTED, false},
                                           ConfigureCase{"WrongPassword", WiFiSTAConnectStatus::ERROR_CONNECT_FAILED,
                                                         true}),
                         [](const ::testing::TestParamInfo<ConfigureCase> &info) { return info.param.name; });

}  // namespace
}  // namespace esphome::wifi::testing
