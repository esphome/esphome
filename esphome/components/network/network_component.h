#pragma once
#include "esphome/core/defines.h"
#if defined(USE_NETWORK) && defined(USE_ESP32)
#include "esphome/core/component.h"

#ifdef USE_NETWORK_DEFAULT_ROUTE
#include "esphome/core/helpers.h"
#include "interface_order.h"
#ifdef USE_NETWORK_UPLINK_CHECK
#include "uplink_check.h"
#endif
// Forward declaration matching esp_netif's own typedef; avoids pulling esp_netif.h
// into this header.
using esp_netif_t = struct esp_netif_obj;
#endif

namespace esphome::network {

#ifdef USE_NETWORK_DEFAULT_ROUTE
#ifdef NETWORK_ACTIVE_INTERFACE_LISTENER_COUNT
/// Deprecated: pass bind_method<&MyClass::handler>(this) to NetworkComponent::add_active_interface_callback() instead.
class ActiveInterfaceListener {
 public:
  virtual void on_active_interface(NetworkInterface interface) = 0;
};
#endif
#endif

class NetworkComponent final : public Component {
 public:
#ifdef USE_NETWORK_DEFAULT_ROUTE
  NetworkComponent();
#endif
  void setup() override;
  void dump_config() override;
  // AFTER_BLUETOOTH: BLE controller must initialize before esp_netif_init per IDF guidance.
  float get_setup_priority() const override { return setup_priority::AFTER_BLUETOOTH; }

#ifdef USE_NETWORK_DEFAULT_ROUTE
  void loop() override;

  /// The interface holding the default route: the first connected one in network: priority order
  /// that the traffic check (network: check:) has not found carrying no traffic, or the first
  /// connected one while all of them are found so; NONE while none is connected.
  NetworkInterface get_active_interface() const { return this->active_interface_; }
#ifdef NETWORK_ACTIVE_INTERFACE_LISTENER_COUNT
  /// Add a callback called from the main loop when the interface holding the default route changes;
  /// needs network.request_active_interface_listener() in to_code.
  template<typename F> void add_active_interface_callback(F &&cb) {
    this->active_interface_callbacks_.add(std::forward<F>(cb));
  }
  ESPDEPRECATED(
      "Pass bind_method<&MyClass::handler>(this) to add_active_interface_callback() instead. Removed in 2027.7.0.",
      "2027.1.0")
  void add_active_interface_listener(ActiveInterfaceListener *listener) {
    this->add_active_interface_callback(bind_method<&ActiveInterfaceListener::on_active_interface>(listener));
  }
#endif
#ifdef USE_NETWORK_UPLINK_CHECK
  void set_uplink_check(uint32_t interval_ms, uint32_t timeout_ms, uint8_t failures, uint8_t successes) {
    this->uplink_check_.configure(interval_ms, timeout_ms, failures, successes);
  }
#endif

 protected:
  // Verify-lwIP-route interval for the settled state; keeps the global lwIP core
  // mutex off the hot loop path.
  static constexpr uint32_t ROUTE_CHECK_INTERVAL_MS = 1000;
  // Last netif this component made the default; avoids redundant esp_netif calls.
  esp_netif_t *default_netif_{nullptr};
  uint32_t last_route_check_{0};
#ifdef NETWORK_ACTIVE_INTERFACE_LISTENER_COUNT
  StaticCallbackManager<NETWORK_ACTIVE_INTERFACE_LISTENER_COUNT, void(NetworkInterface)> active_interface_callbacks_;
#endif
  NetworkInterface active_interface_{NetworkInterface::NETWORK_INTERFACE_NONE};
#ifdef USE_NETWORK_UPLINK_CHECK
  UplinkCheck uplink_check_;
#endif
#endif
};

#ifdef USE_NETWORK_DEFAULT_ROUTE
/// Set by the constructor; network::get_ip_addresses() reports the interface it routes through.
extern NetworkComponent *global_network_component;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
#endif
}  // namespace esphome::network
#endif
