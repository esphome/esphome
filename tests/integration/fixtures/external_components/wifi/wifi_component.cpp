#include "wifi_component.h"

#include "esphome/core/log.h"

namespace esphome::wifi {

static const char *const TAG = "wifi_stub";

WiFiComponent *global_wifi_component = nullptr;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

WiFiComponent::WiFiComponent() { global_wifi_component = this; }

void WiFiComponent::setup() { ESP_LOGI(TAG, "Stub wifi ready"); }

void WiFiComponent::dump_config() { ESP_LOGCONFIG(TAG, "Stub wifi"); }

void WiFiComponent::loop() {
  if (this->list_scan_active_) {
    this->list_scan_active_ = false;
    this->list_ready_ = true;
    this->start_scanning();
  }
  if (this->retrying_)
    this->start_connecting(this->retry_ap_);
}

void WiFiComponent::start_scanning() {
  // Duplicate TestNet entry (weaker) and a hidden entry exercise the
  // should_show_scan_entry dedup and filtering logic
  this->scan_result_.clear();
  this->scan_result_.emplace_back("TestNet", -50, true, false);
  this->scan_result_.emplace_back("TestNet", -60, true, false);
  this->scan_result_.emplace_back("OpenNet", -70, false, false);
  this->scan_result_.emplace_back("", -40, false, true);
  ESP_LOGI(TAG, "Scan complete with %zu results", this->scan_result_.size());
}

void WiFiComponent::set_sta(const WiFiAP &ap) {
  ESP_LOGI(TAG, "set_sta ssid=%s", ap.get_ssid().c_str());
  this->connect_attempts_ = 0;
}

void WiFiComponent::start_connecting(const WiFiAP &ap) {
  if (this->connect_attempts_ != UINT8_MAX)
    this->connect_attempts_++;
  ESP_LOGI(TAG, "start_connecting ssid=%s attempt=%u", ap.get_ssid().c_str(), this->connect_attempts_);
  if (ap.get_ssid() == "BadNet" || (ap.get_ssid() == "LateNet" && this->connect_attempts_ < 3)) {
    this->retry_ap_ = ap;
    this->retrying_ = true;
    return;
  }
  this->retrying_ = false;
  // The join succeeds at once, so the requested network is the connected one
  this->connected_ssid_ = ap.get_ssid().c_str();
}

void WiFiComponent::clear_sta() {
  ESP_LOGI(TAG, "clear_sta");
  this->retrying_ = false;
}

void WiFiComponent::save_wifi_sta(StringRef ssid, StringRef password) {
  ESP_LOGI(TAG, "save_wifi_sta ssid=%s password_len=%zu", ssid.c_str(), password.size());
}

}  // namespace esphome::wifi
