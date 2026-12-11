// Dummy main.cpp file for the PlatformIO project in the git repository.
// Primarily used to get IDE integration working (so the contents here don't
// matter at all, as long as it compiles).
// Not used during runtime nor for CI.

#include <esphome/components/gpio/switch/gpio_switch.h>
#include <esphome/components/logger/logger.h>
#include <esphome/components/esphome/ota/ota_esphome.h>
#include <esphome/components/wifi/wifi_component.h>
#include <esphome/core/application.h>

using namespace esphome;

namespace esphome {
constinit const StringRef APP_NAME("livingroom", 10);
constinit const StringRef APP_FRIENDLY_NAME("LivingRoom", 10);
}  // namespace esphome

void setup() {
  App.pre_setup();
  static logger::Logger log(115200);
  log.pre_setup();

  static wifi::WiFiComponent wifi_component;
  wifi::WiFiAP ap;
  ap.set_ssid("Test SSID");
  ap.set_password("password1");
  wifi_component.add_sta(ap);

  static esphome::ESPHomeOTAComponent ota;
  ota.set_port(8266);

  App.setup();
}

void loop() { App.loop(); }
