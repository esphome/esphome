#include <gtest/gtest.h>

#include "esphome/components/wifi/wifi_component.h"
#include "esphome/core/preferences.h"
#include "host_hooks.h"

namespace esphome::wifi::testing {
namespace {

/// A config with only an AP, so the station credentials come from provisioning.
void setup_ap_only(WiFiComponent &wifi) {
  WiFiAP ap;
  ap.set_ssid("fallback");
  wifi.set_ap(ap);
  wifi.set_reboot_timeout(0);
  wifi.setup();
}

// Credentials saved after a wifi.disable() and wifi.enable() must be under the key the next boot reads.
TEST(WiFiPreferencesTest, CredentialsSavedAfterReEnableAreLoadedAtBoot) {
  WiFiComponent *previous = global_wifi_component;
  host_hooks = HostHooks{};
  {
    WiFiComponent wifi;
#ifdef USE_WIFI_BAND_MODE_SELECT
    BandModeSelect band_mode(wifi);
#endif
    setup_ap_only(wifi);
    wifi.save_wifi_sta("old", "password1");
    wifi.disable();
    wifi.enable();
    wifi.save_wifi_sta("new", "password1");
  }
  WiFiComponent rebooted;
#ifdef USE_WIFI_BAND_MODE_SELECT
  BandModeSelect rebooted_band_mode(rebooted);
#endif
  setup_ap_only(rebooted);
  EXPECT_EQ(rebooted.get_sta().get_ssid(), "new");
  // save_wifi_sta() wrote the preferences file, which a later run would load
  global_preferences->reset();
  global_preferences->sync();
  global_wifi_component = previous;
}

}  // namespace
}  // namespace esphome::wifi::testing
