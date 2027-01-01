#include "sntp_component.h"
#include "esphome/components/network/util.h"
#include "esphome/core/log.h"

#ifdef USE_ESP32
#include "esp_sntp.h"
#elif USE_ESP8266
#include "sntp.h"
#else
#include "lwip/apps/sntp.h"
#endif

namespace esphome::sntp {

ESPHOME_LOG_TAG(TAG, "sntp");

#if defined(USE_ESP32)
SNTPComponent *SNTPComponent::instance = nullptr;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
#endif

void SNTPComponent::setup() {
#if defined(USE_ESP32)
  SNTPComponent::instance = this;
  if (esp_sntp_enabled()) {
    esp_sntp_stop();
  }
  esp_sntp_setoperatingmode(ESP_SNTP_OPMODE_POLL);
  size_t i = 0;
  for (auto &server : this->servers_) {
    esp_sntp_setservername(i++, server);
  }
  esp_sntp_set_sync_interval(this->get_update_interval());
  esp_sntp_set_time_sync_notification_cb([](struct timeval *tv) {
    if (SNTPComponent::instance != nullptr) {
      SNTPComponent::instance->defer([]() { SNTPComponent::instance->time_synced(); });
    }
  });
#else
  sntp_stop();
  sntp_setoperatingmode(SNTP_OPMODE_POLL);

  size_t i = 0;
  for (auto &server : this->servers_) {
    sntp_setservername(i++, server);
  }

#if defined(USE_ESP8266)
  settimeofday_cb([this](bool from_sntp) {
    if (from_sntp)
      this->time_synced();
  });
#endif
#endif
  // loop() starts SNTP once the network is up
}
void SNTPComponent::dump_config() {
  ESP_LOGCONFIG(TAG, "SNTP Time:");
  size_t i = 0;
  for (auto &server : this->servers_) {
    ESP_LOGCONFIG(TAG, "  Server %zu: '%s'", i++, server);
  }
  RealTimeClock::dump_config();
}
void SNTPComponent::update() {
#if !defined(USE_ESP32)
  // Some platforms currently cannot set the sync interval at runtime so we need
  // to do the re-sync by hand for now.
  if (sntp_enabled()) {
    sntp_stop();
    if (network::is_connected()) {
      this->has_time_ = false;
      sntp_init();
    } else {
      this->enable_loop();  // loop() starts it again once connected
    }
  }
#endif
}
void SNTPComponent::loop() {
  // A request sent while the network is down fails, and lwIP then stays on the next server
#if defined(USE_ESP32)
  // lwIP's own resync timer runs here, so also pause SNTP while the network is down.
  // esp_sntp_init() and esp_sntp_stop() are queued to the lwIP task, so act on network changes only.
  const bool connected = network::is_connected();
  if (connected != this->network_up_) {
    this->network_up_ = connected;
    if (connected) {
      esp_sntp_init();
    } else {
      esp_sntp_stop();
    }
  }
#else
  bool started = sntp_enabled();
  if (!started && network::is_connected()) {
    sntp_init();
    started = true;
  }
#endif

// The loop is used to infer whether we have valid time on platforms where we
// cannot tell whether SNTP has succeeded.
// One limitation of this approach is that we cannot tell if it was the SNTP
// component that set the time.
// ESP-IDF and ESP8266 use callbacks from the SNTP task to trigger the
// `on_time_sync` trigger on successful sync events.
#if defined(USE_ESP8266)
  if (started)
    this->disable_loop();
#endif
#if defined(USE_ESP32) || defined(USE_ESP8266)
  // The callback reports syncs; only check once for a clock that was already set at boot
  if (this->boot_time_checked_)
    return;
  this->boot_time_checked_ = true;
#endif

  if (this->has_time_)
    return;

  this->time_synced();
}

void SNTPComponent::time_synced() {
  auto time = this->now();
  this->has_time_ = time.is_valid();
  if (!this->has_time_)
    return;

  ESP_LOGD(TAG, "Synchronized time: %04d-%02d-%02d %02d:%02d:%02d", time.year, time.month, time.day_of_month, time.hour,
           time.minute, time.second);
  this->time_sync_callback_.call();
}

}  // namespace esphome::sntp
