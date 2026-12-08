#pragma once
// Test-only fault: once the first attempt of a provisioning has run for WTEST_INJECT_MS, disconnect the driver
// directly so the attempt fails. Re-arms when the device connects, the attempts reset or a failed provisioning
// cleared the network. Needs
// WiFiComponent::get_connect_attempts() (esphome#23702).
#include "esphome/components/wifi/wifi_component.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#ifdef USE_ESP32
#include <esp_wifi.h>
#else
#include <user_interface.h>
#endif

#ifndef WTEST_INJECT_MS
#define WTEST_INJECT_MS 300
#endif

inline void wtest_inject_tick() {
  static bool armed = true;
  static uint32_t first_seen = 0;
  auto *w = ::esphome::wifi::global_wifi_component;
  uint8_t a = w->get_connect_attempts();
  if (w->is_connected() || a == 0 || !w->has_sta()) {
    armed = true;
    first_seen = 0;
    return;
  }
  if (a != 1 || !armed)
    return;
  uint32_t now = millis();
  if (first_seen == 0) {
    first_seen = now;
    return;
  }
  if (now - first_seen < WTEST_INJECT_MS)
    return;
  armed = false;
#ifdef USE_ESP32
  esp_wifi_disconnect();
#else
  wifi_station_disconnect();
#endif
  ESP_LOGW("wtest", "INJECT first attempt disconnected");
}
