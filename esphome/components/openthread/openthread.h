#pragma once
#include "esphome/core/defines.h"
#ifdef USE_OPENTHREAD

#include "esphome/components/mdns/mdns_component.h"
#include "esphome/components/network/ip_address.h"
#ifdef USE_OPENTHREAD_BORDER_ROUTER
#ifdef USE_OPENTHREAD_BACKBONE_ETHERNET
#include "esphome/components/ethernet/ethernet_component.h"
#else
#include "esphome/components/wifi/wifi_component.h"
#endif
#endif
#include "esphome/core/component.h"
#include "esphome/core/gpio.h"
#include "esphome/core/helpers.h"

#include <openthread/srp_client.h>
#include <openthread/srp_client_buffers.h>
#include <openthread/instance.h>
#include <openthread/thread.h>

#include <atomic>
#include <optional>
#include <vector>

namespace esphome::openthread {

class InstanceLock;

enum class TeardownStage : uint8_t {
  TEARDOWN_STAGE_NOT_STARTED = 0,
  TEARDOWN_STAGE_STOP_IN_PROCESS,
  TEARDOWN_STAGE_COMPLETED,
};

#ifdef ESPHOME_OPENTHREAD_RESPONSE_QUICK_FETCH_COUNT
static_assert(ESPHOME_OPENTHREAD_RESPONSE_QUICK_FETCH_COUNT <= 32, "one bit per response quick fetch slot");
#endif

#ifdef USE_OPENTHREAD_BORDER_ROUTER
#ifdef USE_OPENTHREAD_BACKBONE_ETHERNET
static constexpr const char *const BACKBONE_NAME = "Ethernet";
inline esp_netif_t *backbone_netif() { return ethernet::global_eth_component->get_esp_netif(); }
inline bool backbone_connected() { return ethernet::global_eth_component->is_connected(); }
#else
static constexpr const char *const BACKBONE_NAME = "Wi-Fi";
inline esp_netif_t *backbone_netif() { return wifi::global_wifi_component->get_esp_netif_sta(); }
inline bool backbone_connected() { return wifi::global_wifi_component->is_connected(); }
#endif
#endif

#if defined(USE_OPENTHREAD_BORDER_ROUTER) && defined(USE_OPENTHREAD_BACKBONE_ETHERNET)
class OpenThreadComponent final : public Component, public ethernet::EthernetConnectStateListener {
#elif defined(USE_OPENTHREAD_BORDER_ROUTER)
class OpenThreadComponent final : public Component, public wifi::WiFiConnectStateListener {
#else
class OpenThreadComponent final : public Component {
#endif
 public:
  OpenThreadComponent();
#ifdef USE_OPENTHREAD_RCP_UART
  OpenThreadComponent(uint32_t rcp_baud_rate, uint8_t rcp_rx_pin, uint8_t rcp_tx_pin, GPIOPin *rcp_reset_pin);
#endif
  ~OpenThreadComponent();
  void dump_config() override;
  void setup() override;
#if defined(USE_OPENTHREAD_BORDER_ROUTER) || defined(USE_OPENTHREAD_CONNECT_STATE_LISTENERS)
  /// Delivers connect state changes and follows the border router backbone; sleeps in between
  void loop() override;
#endif
#ifdef USE_OPENTHREAD_BORDER_ROUTER
#ifdef USE_OPENTHREAD_BACKBONE_ETHERNET
  void on_ethernet_connect_state(bool connected) override { this->enable_loop(); }
#else
  void on_wifi_connect_state(StringRef ssid, std::span<const uint8_t, 6> bssid) override { this->enable_loop(); }
#endif
#endif
  bool teardown() override;
  float get_setup_priority() const override {
#ifdef USE_OPENTHREAD_BORDER_ROUTER
    // After every network interface, whichever order network.priority gives them: the backbone netif has to exist
    return setup_priority::BEFORE_CONNECTION;
#else
    return setup_priority::WIFI;
#endif
  }

  bool is_connected() const { return this->connected_; }
#ifdef USE_OPENTHREAD_CONNECT_STATE_LISTENERS
  /// Called on the main loop when is_connected() changes. Reserve a slot with
  /// openthread.request_connect_state_listener() in to_code, then register in setup().
  template<typename F> void add_connect_state_callback(F &&callback) {
    this->connect_state_callbacks_.add(std::forward<F>(callback));
  }
#endif
  /// Returns true once the OpenThread stack is initialized and the OT lock is usable.
  bool is_lock_initialized() const { return this->lock_initialized_; }
#ifdef USE_ESP32
  /// True once the OpenThread task has torn the stack down; its lock never comes back
  bool is_task_exited() const { return this->task_exited_; }
#endif
  network::IPAddresses get_ip_addresses();
  std::optional<otIp6Address> get_omr_address();
  void on_factory_reset(void (*callback)());
#ifdef USE_OPENTHREAD_SRP
  void defer_factory_reset_external_callback();
#endif

  /// Returns nullptr when no explicit use_address is configured and the address is
  /// derived at runtime from the device name (see network::get_use_address_to()).
  const char *get_use_address() const { return this->use_address_; }
  void set_use_address(const char *use_address) { this->use_address_ = use_address; }
#if CONFIG_OPENTHREAD_MTD
  void set_poll_period(uint32_t poll_period) { this->poll_period_ = poll_period; }
  uint32_t get_poll_period() const { return this->poll_period_; }
#endif
  /// Set the poll period and re-apply the link mode under the OT lock; a warning only on FTD builds.
  void apply_poll_period(uint32_t poll_period);
#if CONFIG_OPENTHREAD_MTD
#ifdef ESPHOME_OPENTHREAD_RESPONSE_QUICK_FETCH_COUNT
  /// Register one instance that waits for responses on a sleepy child and return its slot. Call once per instance,
  /// from setup(), after its to_code called openthread.reserve_response_quick_fetch(). response_fetched, when set, is
  /// asked before each poll and ends the slot's wait once it returns true; its instance must stay valid.
  uint8_t register_response_quick_fetch(InstanceCallback<bool()> response_fetched = {});
  /// A sleepy child (poll_period over 188 ms) polls its parent up to 8 times, 188 ms apart, instead of waiting for
  /// the next poll; a new request refills the count. Polls stop when no slot waits any more. Main loop only.
  void start_response_quick_fetch(uint8_t slot);
  /// The slot's response has been fetched.
  void stop_response_quick_fetch(uint8_t slot);
#endif
#endif
  void set_output_power(int8_t output_power) { this->output_power_ = output_power; }
  void set_connected(bool connected) { this->connected_ = connected; }
  static void on_state_changed(otChangedFlags flags, void *context);
#ifdef USE_OPENTHREAD_RCP_UART
  static void rcp_failure_handler();
#endif

 protected:
  /** Apply link mode, poll period, and the derived child timeout / supervision settings.
   * Callers running outside the OpenThread task must hold InstanceLock.
   */
  void apply_linkmode_(otInstance *instance);
#if CONFIG_OPENTHREAD_MTD
#ifdef ESPHOME_OPENTHREAD_RESPONSE_QUICK_FETCH_COUNT
  void schedule_response_poll_();
  void send_response_poll_();
  void stop_response_polls_();
#endif
#endif
#ifdef USE_ESP32
  void ot_main_();
  void mark_task_failed_(const LogString *reason);
#endif
#if defined(USE_OPENTHREAD_BORDER_ROUTER) && defined(USE_ESP32)
  void start_border_router_();
  void retry_border_router_later_(const LogString *reason);
#endif
#ifdef USE_OPENTHREAD_BORDER_ROUTER
  bool has_border_router_flag_(uint8_t flag) const { return (this->border_router_flags_.load() & flag) != 0; }
  /// Sets or clears one flag; returns whether it was set before
  bool set_border_router_flag_(uint8_t flag, bool on) {
    const uint8_t old = on ? this->border_router_flags_.fetch_or(flag)
                           : this->border_router_flags_.fetch_and(static_cast<uint8_t>(~flag));
    return (old & flag) != 0;
  }
#endif
#ifdef USE_OPENTHREAD_RCP_UART
  void reset_rcp_(bool recovery_attempt);
#endif

  std::optional<otIp6Address> get_omr_address_(InstanceLock &lock);
  otInstance *get_openthread_instance_();
  int openthread_stop_();
#ifdef USE_OPENTHREAD_SRP
  void (*factory_reset_external_callback_)(){nullptr};
#endif
#ifdef USE_OPENTHREAD_CONNECT_STATE_LISTENERS
  StaticCallbackManager<ESPHOME_OPENTHREAD_CONNECT_STATE_MAX_LISTENERS, void(bool)> connect_state_callbacks_;
  void deliver_connect_state_();
#endif
#if CONFIG_OPENTHREAD_MTD
  uint32_t poll_period_{0};
#ifdef ESPHOME_OPENTHREAD_RESPONSE_QUICK_FETCH_COUNT
  StaticVector<InstanceCallback<bool()>, ESPHOME_OPENTHREAD_RESPONSE_QUICK_FETCH_COUNT> response_quick_fetches_;
  uint32_t response_polls_waiting_{0};  // one bit per response quick fetch slot
#endif
#endif
  std::optional<int8_t> output_power_{};
  std::atomic<bool> lock_initialized_{false};
  std::atomic<TeardownStage> teardown_stage_{TeardownStage::TEARDOWN_STAGE_NOT_STARTED};
  std::atomic<bool> connected_{false};
#ifdef USE_OPENTHREAD_CONNECT_STATE_LISTENERS
  bool delivered_connected_{false};
#endif
#ifdef USE_ESP32
  std::atomic<bool> task_exited_{false};
#endif
#if CONFIG_OPENTHREAD_MTD
  bool timeouts_derived_{false};
#ifdef ESPHOME_OPENTHREAD_RESPONSE_QUICK_FETCH_COUNT
  uint8_t remaining_response_polls_{0};
#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_VERY_VERBOSE
  uint8_t response_polls_sent_{0};
#endif
#endif
#endif
#ifdef USE_OPENTHREAD_RCP_UART
  uint32_t rcp_baud_rate_{0};
  uint8_t rcp_rx_pin_{0};
  uint8_t rcp_tx_pin_{0};
  GPIOPin *rcp_reset_pin_{nullptr};
  // Both only touched on the OpenThread task, by the failure handler
  uint8_t rcp_reset_attempts_{0};
  uint32_t last_rcp_reset_ms_{0};
  static constexpr uint32_t RCP_RESET_FORGET_MS = 10 * 60 * 1000;
#endif
#ifdef USE_OPENTHREAD_BORDER_ROUTER
  // border_router_flags_ bits, shared with the OpenThread task
  static constexpr uint8_t MAINLOOP_RUNNING = 1 << 0;
  static constexpr uint8_t BORDER_ROUTER_STARTED = 1 << 1;
  static constexpr uint8_t BORDER_ROUTER_START_REQUESTED = 1 << 2;
  static constexpr uint8_t MAINLOOP_EXIT_REQUESTED = 1 << 3;
  std::atomic<uint8_t> border_router_flags_{0};
  bool backbone_up_{false};  // what the stack was told about the infra interface last
#endif

 private:
  // Stores a pointer to a string literal (static storage duration).
  // ONLY set from Python-generated code with string literals - never dynamic strings.
  const char *use_address_{nullptr};
};

extern OpenThreadComponent *global_openthread_component;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

#ifdef USE_OPENTHREAD_SRP
class OpenThreadSrpComponent final : public Component {
 public:
  void set_mdns(esphome::mdns::MDNSComponent *mdns) { this->mdns_ = mdns; }
  // This has to run after the mdns component or else no services are available to advertise
  float get_setup_priority() const override { return this->mdns_->get_setup_priority() - 1.0f; }
  void setup() override;
  static void srp_callback(otError err, const otSrpClientHostInfo *host_info, const otSrpClientService *services,
                           const otSrpClientService *removed_services, void *context);
  static void srp_start_callback(const otSockAddr *server_socket_address, void *context);
  static void srp_factory_reset_callback(otError err, const otSrpClientHostInfo *host_info,
                                         const otSrpClientService *services, const otSrpClientService *removed_services,
                                         void *context);

 protected:
  esphome::mdns::MDNSComponent *mdns_{nullptr};
  std::vector<std::unique_ptr<uint8_t[]>> memory_pool_;
  void *pool_alloc_(size_t size);
};
#endif

// RAII guard for the OpenThread API lock. Modeled on std::unique_lock: the
// guard may or may not own the lock (try_acquire can fail), so check it with
// operator bool before use. Non-copyable and non-movable: the factories return
// by value via guaranteed copy elision, so a guard is never duplicated and the
// lock is released exactly once, when the owning guard goes out of scope.
class InstanceLock {
 public:
  // May fail to acquire within delay ms; check the returned guard with operator bool.
  static InstanceLock try_acquire(int delay);
  // Blocks until the lock is held.
  static InstanceLock acquire();
  InstanceLock(const InstanceLock &) = delete;
  InstanceLock(InstanceLock &&) = delete;
  InstanceLock &operator=(const InstanceLock &) = delete;
  InstanceLock &operator=(InstanceLock &&) = delete;
  ~InstanceLock();

  explicit operator bool() const { return this->owns_; }

  // Returns the global openthread instance. Only valid on an owning guard
  // (operator bool is true); the instance must not be used without the lock held.
  otInstance *get_instance();

 private:
  explicit InstanceLock(bool owns) : owns_(owns) {}
  bool owns_;
};

}  // namespace esphome::openthread
#endif
