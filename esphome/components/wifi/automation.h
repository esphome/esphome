#pragma once

#include "esphome/core/defines.h"
#ifdef USE_WIFI
#include "wifi_component.h"

namespace esphome::wifi {

template<typename... Ts> class WiFiConfigureAction final : public Action<Ts...>, public Component {
 public:
  TEMPLATABLE_VALUE(std::string, ssid)
  TEMPLATABLE_VALUE(std::string, password)
  TEMPLATABLE_VALUE(bool, save)
  TEMPLATABLE_VALUE(uint32_t, connection_timeout)

  void play(const Ts &...x) override {
    // From on_boot: wait for setup() to load the saved network, which is the one to go back to
    if (!global_wifi_component->is_ready()) {
      this->defer([this, x...]() { this->play(x...); });
      return;
    }
    auto ssid = this->ssid_.value(x...);
    auto password = this->password_.value(x...);
    // Avoid multiple calls
    if (this->connecting_)
      return;
    // If already connected to the same AP, do nothing. The SSID alone can be from a failed attempt
    char ssid_buf[SSID_BUFFER_SIZE];
    if (global_wifi_component->is_connected() &&
        strcmp(global_wifi_component->wifi_ssid_to(ssid_buf), ssid.c_str()) == 0) {
      // Callback to notify the user that the connection was successful
      if (this->on_connect_ != nullptr)
        this->on_connect_();
      return;
    }
    this->old_networks_ = global_wifi_component->begin_configure();
    if (this->old_networks_ == nullptr) {
      if (this->on_error_ != nullptr)
        this->on_error_();
      return;
    }
    WiFiAP new_sta;
    new_sta.set_ssid(ssid);
    new_sta.set_password(password);
    this->save_new_ = this->save_.value(x...);
    // Disable WiFi
    global_wifi_component->disable();
    // Set the state to connecting
    this->connecting_ = true;
    // Saved by loop() once it is connected, so a network that does not work never replaces the saved one
    global_wifi_component->set_sta(new_sta);
    global_wifi_component->enable();
    // Set timeout for the connection
    this->set_timeout(CONNECT_TIMEOUT_ID, this->connection_timeout_.value(x...), [this, x...]() {
      // If the timeout is reached, stop connecting and go back to the old networks
      global_wifi_component->disable();
      global_wifi_component->set_networks(*this->old_networks_);
      this->old_networks_.reset();
      global_wifi_component->enable();
      // Start a timeout for the fallback if the connection to the old AP fails
      this->set_timeout(FALLBACK_TIMEOUT_ID, this->connection_timeout_.value(x...),
                        [this]() { this->finish_(FALLBACK_TIMEOUT_ID, this->on_error_); });
    });
  }

  void set_on_connect(void (*callback)()) { this->on_connect_ = callback; }
  void set_on_error(void (*callback)()) { this->on_error_ = callback; }

  void loop() override {
    if (!this->connecting_ || !global_wifi_component->is_connected())
      return;
    if (this->old_networks_ != nullptr) {
      const WiFiAP &new_sta = global_wifi_component->get_networks()[0];
      char ssid_buf[SSID_BUFFER_SIZE];
      if (new_sta.get_ssid() != global_wifi_component->wifi_ssid_to(ssid_buf))
        return;  // Not reported yet, or still the old connection
      if (this->save_new_)
        global_wifi_component->store_wifi_sta(new_sta.get_ssid().c_str(), new_sta.get_password().c_str());
      this->finish_(CONNECT_TIMEOUT_ID, this->on_connect_);
    } else {
      // Back on an old network
      this->finish_(FALLBACK_TIMEOUT_ID, this->on_error_);
    }
  }

 protected:
  static constexpr uint32_t CONNECT_TIMEOUT_ID = 0;
  static constexpr uint32_t FALLBACK_TIMEOUT_ID = 1;

  void finish_(uint32_t timeout_id, void (*callback)()) {
    this->cancel_timeout(timeout_id);
    this->old_networks_.reset();
    this->connecting_ = false;
    global_wifi_component->end_configure();
    if (callback != nullptr)
      callback();
  }

  bool connecting_{false};
  bool save_new_{false};
  /// Set only while the new network is tried
  RAMUniquePtr<WiFiComponent::NetworkList> old_networks_;
  void (*on_connect_)(){nullptr};
  void (*on_error_)(){nullptr};
};

}  // namespace esphome::wifi
#endif
