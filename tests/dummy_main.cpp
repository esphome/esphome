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
  auto *log = new logger::Logger(115200);  // NOLINT
  log->pre_setup();
  App.register_component_(log);

  auto *wifi = new wifi::WiFiComponent();  // NOLINT
  App.register_component_(wifi);
  wifi::WiFiAP ap;
  ap.set_ssid("Test SSID");
  ap.set_password("password1");
  wifi->add_sta(ap);

  auto *ota = new esphome::ESPHomeOTAComponent();  // NOLINT
  ota->set_port(8266);
  App.register_component_(ota);

  App.setup();
}

void loop() { App.loop(); }
