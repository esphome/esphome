#include "esphome/core/defines.h"
#if defined(USE_RP2) && defined(USE_MDNS)

#include "esphome/components/network/ip_address.h"
#include "esphome/components/network/util.h"
#include "esphome/core/application.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "mdns_component.h"
// wifi_component.h / ethernet_component.h are pulled in transitively by
// mdns_component.h when their respective listener defines are active.

// Arduino-Pico's PolledTimeout.h (pulled in by ESP8266mDNS.h) redefines IRAM_ATTR to empty.
#pragma push_macro("IRAM_ATTR")
#undef IRAM_ATTR
#include <ESP8266mDNS.h>
#pragma pop_macro("IRAM_ATTR")

namespace esphome::mdns {

static void register_rp2(MDNSComponent *, StaticVector<MDNSService, MDNS_SERVICE_COUNT> &services) {
  MDNS.begin(App.get_name().c_str());

  for (const auto &service : services) {
    // ESP8266mDNS always adds the leading underscore itself, so strip it here.
    auto *proto = MDNS_STR_ARG(service.proto);
    while (*proto == '_') {
      proto++;
    }
    auto *service_type = MDNS_STR_ARG(service.service_type);
    while (*service_type == '_') {
      service_type++;
    }
    uint16_t port = service.port.value();
    MDNS.addService(service_type, proto, port);
    for (const auto &record : service.txt_records) {
      MDNS.addServiceTxt(service_type, proto, MDNS_STR_ARG(record.key), MDNS_STR_ARG(record.value));
    }
  }
}

#ifdef USE_MDNS_EVENT_DRIVEN_POLLING
void MDNSComponent::poll_() { MDNS.update(); }
#endif

#ifdef USE_MDNS_DYNAMIC_NETWORK_TXT
ESPHOME_LOG_TAG(TAG, "mdns");

bool MDNSComponent::publish_network_txt_(const char *network) {
  // LEAmDNS replaces the value of an existing key; announce() sends the change
  if (!MDNS.addServiceTxt("esphomelib", "tcp", "network", network)) {
    ESP_LOGW(TAG, "Failed to update network TXT");
    return false;
  }
  MDNS.announce();
  this->start_polling_window_();
  return true;
}
#endif

void MDNSComponent::setup() {
#ifdef USE_MDNS_EVENT_DRIVEN_POLLING
  // loop() runs only while a polling window is open
  this->disable_loop();
#endif
#ifdef USE_MDNS_DYNAMIC_NETWORK_TXT
  // No-op until the first IP-up event registers the services
  this->set_interval(NETWORK_TXT_CHECK_INTERVAL_MS,
                     [this]() { this->update_network_txt_(this->connected_network_()); });
#endif
  // arduino-pico stubs out LwipIntf::stateUpCB (the netif status callback LEAmDNS uses
  // on ESP8266 for auto-restart), so we must drive begin()/notifyAPChange() from our
  // own IP state listener. Both WiFi and Ethernet have the same listener signature —
  // one on_ip_state_() handler serves both.
#ifdef USE_MDNS_WIFI_LISTENER
  wifi::global_wifi_component->add_ip_state_callback(bind_method<&MDNSComponent::on_ip_state_>(this));
#ifdef USE_WIFI_AP_START_LISTENERS
  // arduino-pico never tells LEAmDNS that the fallback AP came up
  wifi::global_wifi_component->add_ap_start_callback(bind_method<&MDNSComponent::begin_or_restart_>(this));
#endif
  // AFTER_CONNECTION priority means the network may already be up; the listener only
  // fires on subsequent changes, so seed the current state.
  {
    auto *wifi = wifi::global_wifi_component;
    const auto ips = wifi->wifi_sta_ip_addresses();
    if (ips[0].is_set()) {
      this->on_ip_state_(ips, wifi->get_dns_address(0), wifi->get_dns_address(1));
    }
#ifdef USE_WIFI_AP_START_LISTENERS
    // The AP can start while setup waits for the station, before the callback above exists
    else if (wifi->is_ap_active()) {
      this->begin_or_restart_();
    }
#endif
  }
#endif
#ifdef USE_MDNS_ETHERNET_LISTENER
  ethernet::global_eth_component->add_ip_state_callback(bind_method<&MDNSComponent::on_ip_state_>(this));
  if (ethernet::global_eth_component->is_connected()) {
    const auto ips = ethernet::global_eth_component->get_ip_addresses();
    if (ips[0].is_set()) {
      this->on_ip_state_(ips, network::IPAddress{}, network::IPAddress{});
    }
  }
#endif
}

#ifdef USE_MDNS_EVENT_DRIVEN_POLLING
void MDNSComponent::on_ip_state_(const network::IPAddresses &ips, const network::IPAddress &,
                                 const network::IPAddress &) {
  // Listener only fires on IP acquisition (not loss); every event is a fresh IP.
  if (ips[0].is_set()) {
    this->begin_or_restart_();
  }
}

void MDNSComponent::begin_or_restart_() {
  if (!this->initialized_) {
    this->setup_buffers_and_register_(register_rp2);
    this->initialized_ = true;
  } else {
    MDNS.notifyAPChange();
  }
  this->start_polling_window_();
}
#endif

void MDNSComponent::on_shutdown() {
  MDNS.close();
  delay(40);
}

}  // namespace esphome::mdns

#endif
