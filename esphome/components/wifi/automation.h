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
    // Create a new WiFiAP object with the new SSID and password
    this->new_sta_.set_ssid(ssid);
    this->new_sta_.set_password(password);
    this->old_networks_ = global_wifi_component->get_networks();
    this->save_new_ = this->save_.value(x...);
    // Disable WiFi
    global_wifi_component->disable();
    // Set the state to connecting
    this->connecting_ = true;
    // Saved by loop() once it is connected, so a network that does not work never replaces the saved one
    global_wifi_component->set_sta(this->new_sta_);
    global_wifi_component->enable(false);
    // Set timeout for the connection
    this->set_timeout(CONNECT_TIMEOUT_ID, this->connection_timeout_.value(x...), [this, x...]() {
      // If the timeout is reached, stop connecting and go back to the old networks
      global_wifi_component->disable();
      global_wifi_component->set_networks(this->old_networks_);
      global_wifi_component->enable(false);
      // Start a timeout for the fallback if the connection to the old AP fails
      this->set_timeout(FALLBACK_TIMEOUT_ID, this->connection_timeout_.value(x...), [this]() {
        this->connecting_ = false;
        if (this->on_error_ != nullptr)
          this->on_error_();
      });
    });
  }

  void set_on_connect(void (*callback)()) { this->on_connect_ = callback; }
  void set_on_error(void (*callback)()) { this->on_error_ = callback; }

  void loop() override {
    if (!this->connecting_)
      return;
    if (global_wifi_component->is_connected()) {
      // The WiFi is connected, stop the timeout and reset the connecting flag
      this->cancel_timeout(CONNECT_TIMEOUT_ID);
      this->cancel_timeout(FALLBACK_TIMEOUT_ID);
      this->connecting_ = false;
      char ssid_buf[SSID_BUFFER_SIZE];
      if (strcmp(global_wifi_component->wifi_ssid_to(ssid_buf), this->new_sta_.get_ssid().c_str()) == 0) {
        if (this->save_new_)
          global_wifi_component->save_wifi_sta(this->new_sta_.get_ssid(), this->new_sta_.get_password());
        // Callback to notify the user that the connection was successful
        if (this->on_connect_ != nullptr)
          this->on_connect_();
      } else {
        // Callback to notify the user that the connection failed
        if (this->on_error_ != nullptr)
          this->on_error_();
      }
    }
  }

 protected:
  static constexpr uint32_t CONNECT_TIMEOUT_ID = 0;
  static constexpr uint32_t FALLBACK_TIMEOUT_ID = 1;

  bool connecting_{false};
  bool save_new_{false};
  WiFiAP new_sta_;
  WiFiComponent::NetworkList old_networks_;
  void (*on_connect_)(){nullptr};
  void (*on_error_)(){nullptr};
};

}  // namespace esphome::wifi
#endif
