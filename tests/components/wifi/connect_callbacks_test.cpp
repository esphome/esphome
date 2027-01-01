#include <gtest/gtest.h>

#include "esphome/components/wifi/wifi_component.h"
#include "host_hooks.h"

namespace esphome::wifi::testing {
namespace {

constexpr bssid_t BSSID_A = {0x02, 0x00, 0x00, 0x00, 0x00, 0x0A};
constexpr int LOOPS_PER_STEP = 3;

int connects_fired = 0;     // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
int disconnects_fired = 0;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
int ap_starts_fired = 0;    // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
int ap_stops_fired = 0;     // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

void on_connect() { connects_fired++; }
void on_connect_disable() {
  connects_fired++;
  global_wifi_component->disable();
}
void on_disconnect() { disconnects_fired++; }
void on_ap_start() { ap_starts_fired++; }
void on_ap_stop() { ap_stops_fired++; }

struct CallbackCase {
  const char *name;
  /// False leaves the slots unset, as safe mode does.
  bool registered;
};

class WiFiConnectCallbacksTest : public ::testing::TestWithParam<CallbackCase> {
 protected:
  void SetUp() override {
    host_hooks = HostHooks{};
    connects_fired = disconnects_fired = ap_starts_fired = ap_stops_fired = 0;
    // A clock jump would otherwise reboot, which exits the host binary
    this->wifi_.set_reboot_timeout(0);
    if (GetParam().registered) {
      this->wifi_.set_on_connect(on_connect);
      this->wifi_.set_on_disconnect(on_disconnect);
      this->wifi_.set_on_ap_start(on_ap_start);
      this->wifi_.set_on_ap_stop(on_ap_stop);
    }
  }
  void TearDown() override { global_wifi_component = this->previous_global_; }

  void loop_() {
    for (int i = 0; i < LOOPS_PER_STEP; i++)
      this->wifi_.loop();
  }

  /// Count a registered callback should reach; unset slots never fire.
  int expected_(int fired) const { return GetParam().registered ? fired : 0; }

  /// Joins "home" and lets loop() see the driver report the connection.
  void connect_() {
    this->wifi_.add_sta(make_ap("home"));
    host_hooks.scan_results = {make_result("home", BSSID_A)};
    this->wifi_.start_scanning();
    this->wifi_.check_scanning_finished(millis());
    ASSERT_EQ(host_hooks.connects, 1);
    host_hooks.connect_status = WiFiSTAConnectStatus::CONNECTED;
    this->loop_();
    ASSERT_TRUE(this->wifi_.is_connected());
  }

  WiFiComponent *previous_global_{global_wifi_component};
  WiFiComponent wifi_;
};

TEST_P(WiFiConnectCallbacksTest, ConnectFiresOnceWhileConnected) {
  this->connect_();
  EXPECT_EQ(connects_fired, this->expected_(1));

  this->loop_();

  EXPECT_EQ(connects_fired, this->expected_(1));
  EXPECT_EQ(disconnects_fired, 0);
}

TEST_P(WiFiConnectCallbacksTest, DisconnectFiresOnceWhileDisconnected) {
  this->connect_();

  host_hooks.connect_status = WiFiSTAConnectStatus::IDLE;
  host_hooks.events_processed = true;
  this->loop_();
  ASSERT_FALSE(this->wifi_.is_connected());
  EXPECT_EQ(disconnects_fired, this->expected_(1));

  this->loop_();

  EXPECT_EQ(disconnects_fired, this->expected_(1));
  EXPECT_EQ(connects_fired, this->expected_(1));
}

TEST_P(WiFiConnectCallbacksTest, DisableEndsTheConnectionAtOnce) {
  this->connect_();

  // The driver has not reported the disconnect yet, as right after wifi.configure's disable()
  this->wifi_.disable();
  EXPECT_FALSE(this->wifi_.is_connected());

  this->loop_();
  EXPECT_EQ(disconnects_fired, this->expected_(1));
}

TEST_P(WiFiConnectCallbacksTest, DisableInOnConnectStillFiresOnDisconnect) {
  this->wifi_.set_on_connect(on_connect_disable);
  this->wifi_.set_on_disconnect(on_disconnect);
  this->wifi_.add_sta(make_ap("home"));
  host_hooks.scan_results = {make_result("home", BSSID_A)};
  this->wifi_.start_scanning();
  this->wifi_.check_scanning_finished(millis());
  host_hooks.connect_status = WiFiSTAConnectStatus::CONNECTED;

  this->loop_();

  EXPECT_FALSE(this->wifi_.is_connected());
  EXPECT_EQ(connects_fired, 1);
  EXPECT_EQ(disconnects_fired, 1);
}

TEST_P(WiFiConnectCallbacksTest, NothingFiresWithoutAConnection) {
  this->wifi_.add_sta(make_ap("home"));
  this->loop_();

  EXPECT_EQ(connects_fired, 0);
  EXPECT_EQ(disconnects_fired, 0);
}

TEST_P(WiFiConnectCallbacksTest, APStartAndStopFireOncePerChange) {
  WiFiAP ap;
  ap.set_ssid("fallback");
  this->wifi_.set_ap(ap);
  this->wifi_.start();
  ASSERT_EQ(host_hooks.ap_starts, 1);

  this->loop_();
  EXPECT_EQ(ap_starts_fired, this->expected_(1));
  EXPECT_EQ(ap_stops_fired, 0);

  this->wifi_.disable();
  this->loop_();
  EXPECT_EQ(ap_starts_fired, this->expected_(1));
  EXPECT_EQ(ap_stops_fired, this->expected_(1));

  this->wifi_.enable();
  ASSERT_EQ(host_hooks.ap_starts, 2);
  this->loop_();
  EXPECT_EQ(ap_starts_fired, this->expected_(2));
  EXPECT_EQ(ap_stops_fired, this->expected_(1));
}

INSTANTIATE_TEST_SUITE_P(Slots, WiFiConnectCallbacksTest,
                         ::testing::Values(CallbackCase{"Registered", true}, CallbackCase{"UnsetInSafeMode", false}),
                         [](const ::testing::TestParamInfo<CallbackCase> &info) { return info.param.name; });

}  // namespace
}  // namespace esphome::wifi::testing
