#pragma once

#include "esphome/core/defines.h"
#ifdef USE_API
#include "api_buffer.h"
// Must precede clients_ so APIConnection is complete for default_delete (libc++).
#include "api_connection.h"
#if defined(USE_API_NOISE) || defined(USE_NOISE_SPARE_EPHEMERAL)
// Only present in the build when the noise component is loaded
#include "esphome/components/noise/noise.h"
#endif
#include "api_pb2.h"
#include "api_pb2_service.h"
#include "api_outgoing_connection.h"
#include "esphome/components/socket/socket.h"
#include "esphome/core/automation.h"
#ifdef USE_API_USER_DEFINED_ACTION_RESPONSES_JSON
#include "esphome/components/json/json_util.h"
#endif
#include "esphome/core/component.h"
#include "esphome/core/entity_base.h"
#include "esphome/core/entity_includes.h"
#include "esphome/core/log.h"
#include "esphome/core/string_ref.h"
#ifdef USE_PROVISIONING
#include "esphome/components/provisioning/provisioning.h"
#endif
#ifdef USE_LOGGER
#include "esphome/components/logger/logger.h"
#endif
#ifdef USE_CAMERA
#include "esphome/components/camera/camera.h"
#endif
#if defined(USE_API_IDLE_LOOP_OFF) && defined(USE_WIFI)
#include "esphome/components/wifi/wifi_component.h"
#endif
#if defined(USE_API_IDLE_LOOP_OFF) && defined(USE_ETHERNET)
#include "esphome/components/ethernet/ethernet_component.h"
#endif
#if defined(USE_API_IDLE_LOOP_OFF) && defined(USE_OPENTHREAD)
#include "esphome/components/openthread/openthread.h"
#endif

#include <array>
#include <cstring>
#include <memory>
#include <span>
#include <type_traits>
#include <vector>

namespace esphome::api {

#ifdef USE_API_USER_DEFINED_ACTIONS
// Forward declaration - full definition in user_services.h
class UserServiceDescriptor;
#endif

#ifdef USE_API_NOISE
struct SavedNoisePsk {
  noise::psk_t psk;
} PACKED;  // NOLINT
#endif
#if defined(USE_API_NOISE) && defined(USE_OTA_ENCRYPTION_PROVISIONED)
/// One-shot read of the provisioned key for a boot without an api server (safe mode); false when
/// there is no key
bool load_saved_noise_psk(noise::psk_t &out);
#endif

class APIServer final : public Component
#ifdef USE_CAMERA
    ,
                        public camera::CameraListener
#endif
#if defined(USE_API_IDLE_LOOP_OFF) && defined(USE_WIFI)
    ,
                        public wifi::WiFiConnectStateListener
#endif
#if defined(USE_API_IDLE_LOOP_OFF) && defined(USE_ETHERNET)
    ,
                        public ethernet::EthernetConnectStateListener
#endif
#if defined(USE_API_IDLE_LOOP_OFF) && defined(USE_OPENTHREAD)
    ,
                        public openthread::OpenThreadConnectStateListener
#endif
{
 public:
  APIServer();
  void setup() override;
  uint16_t get_port() const { return this->port_; }
  float get_setup_priority() const override { return setup_priority::AFTER_WIFI; }
  void loop() override;
  void dump_config() override;
  void on_shutdown() override;
  bool teardown() override;
#ifdef USE_API_IDLE_LOOP_OFF
  // loop() drops the clients when the network is lost and refills the spare key when it is back
#ifdef USE_WIFI
  void on_wifi_connect_state(StringRef /*ssid*/, std::span<const uint8_t, 6> /*bssid*/) override {
    this->enable_loop_soon_any_context();
  }
#endif
#ifdef USE_ETHERNET
  void on_ethernet_connect_state(bool /*connected*/) override { this->enable_loop_soon_any_context(); }
#endif
#ifdef USE_OPENTHREAD
  void on_openthread_connect_state(bool /*connected*/) override { this->enable_loop_soon_any_context(); }
#endif
#endif
#ifdef USE_LOGGER
  void on_log(uint8_t level, const char *tag, const char *message, size_t message_len);
#endif
#ifdef USE_CAMERA
  void on_camera_image(const std::shared_ptr<camera::CameraImage> &image) override;
  // Scheduler id for the stream stop timer; action call timers use ids from 1
  static constexpr uint32_t CAMERA_STOP_STREAM_ID = 0;
#endif
  void set_port(uint16_t port) { this->port_ = port; }
  void set_reboot_timeout(uint32_t reboot_timeout) { this->reboot_timeout_ = reboot_timeout; }
  void set_batch_delay(uint16_t batch_delay) { this->batch_delay_ = batch_delay; }
  uint16_t get_batch_delay() const { return batch_delay_; }
  void set_listen_backlog(uint8_t listen_backlog) { this->listen_backlog_ = listen_backlog; }

  // Get reference to shared buffer for API connections
  APIBuffer &get_shared_buffer_ref() { return shared_write_buffer_; }

#ifdef USE_API_NOISE
#ifndef USE_API_NOISE_PSK_FROM_YAML
  // Runtime key changes exist for the provisioning path only (not lambdas);
  // with a yaml key they compile out
  bool save_noise_psk(noise::psk_t psk, bool make_active = true);
  bool clear_noise_psk(bool make_active = true);
#endif
  /// psk points at 32 bytes that live in flash for the life of the program
  void set_noise_psk(const uint8_t *psk) { this->noise_ctx_.set_psk(psk); }
  noise::NoiseContext &get_noise_ctx() { return this->noise_ctx_; }
#endif  // USE_API_NOISE
#ifdef USE_API_OUTGOING_CONNECTION
  // Called by APIConnection when a client declares itself a dial-back target in its hello
  void on_outgoing_target_client(APIConnection *conn);
#endif

// State callbacks (generated from api_entity_types.h)
// NOLINTBEGIN(bugprone-macro-parentheses)
#define API_ENTITY_TYPE_(type, name, info)
#define API_STATE_ENTITY_TYPE_(type, name, info, state, callback) \
  void on_##callback(type *obj) { this->on_state_<state>(obj); }
#include "api_entity_types.h"
#undef API_ENTITY_TYPE_
#undef API_STATE_ENTITY_TYPE_
  // NOLINTEND(bugprone-macro-parentheses)
#ifdef USE_API_HOMEASSISTANT_SERVICES
  /// Returns false when no subscribed client took the request, so it was dropped.
  bool send_homeassistant_action(const HomeassistantActionRequest &call);

#ifdef USE_API_HOMEASSISTANT_ACTION_RESPONSES
  // Action response handling
  using ActionResponseCallback = std::function<void(const class ActionResponse &)>;
  /// Call ids shared by every action that waits for a response, starting at 1.
  uint32_t next_action_response_call_id() { return ++this->action_response_call_id_; }
  /// Keeps the callback until the response comes, or fails it with "Not sent" on the next loop pass when `sent` is
  /// false.
  void register_action_response_callback(uint32_t call_id, bool sent, ActionResponseCallback callback);
#ifdef USE_API_HOMEASSISTANT_ACTION_RESPONSES_JSON
  void handle_action_response(uint32_t call_id, bool success, StringRef error_message, const uint8_t *response_data,
                              size_t response_data_len);
#else
  void handle_action_response(uint32_t call_id, bool success, StringRef error_message);
#endif  // USE_API_HOMEASSISTANT_ACTION_RESPONSES_JSON
#endif  // USE_API_HOMEASSISTANT_ACTION_RESPONSES
#endif  // USE_API_HOMEASSISTANT_SERVICES
#ifdef USE_API_USER_DEFINED_ACTIONS
  void initialize_user_services(std::initializer_list<UserServiceDescriptor *> services) {
    this->user_services_.assign(services);
  }
#ifdef USE_API_CUSTOM_SERVICES
  // Only compile push_back method when custom_services: true (external components)
  void register_user_service(UserServiceDescriptor *descriptor) { this->user_services_.push_back(descriptor); }
#endif
#ifdef USE_API_USER_DEFINED_ACTION_RESPONSES
  // Action call context management - supports concurrent calls from multiple clients
  // Returns server-generated action_call_id to avoid collisions when clients use same call_id
  uint32_t register_active_action_call(uint32_t client_call_id, APIConnection *conn);
  void unregister_active_action_call(uint32_t action_call_id);
  void unregister_active_action_calls_for_connection(APIConnection *conn);
  // Send response for a specific action call (uses action_call_id, sends client_call_id in response)
#ifdef USE_API_USER_DEFINED_ACTION_RESPONSES_JSON
  void send_action_response(uint32_t action_call_id, bool success, StringRef error_message,
                            const uint8_t *response_data = nullptr, size_t response_data_len = 0);
  /// Send a response whose data `build` writes into a JSON root; with `with_data` false (an optional response the
  /// client did not ask for), only the status. api.respond passes its data: lambda; the template only forwards it
  /// to one shared out-of-line body.
  template<typename F>
  void send_action_response_json(uint32_t action_call_id, bool success, StringRef error_message, F &&build,
                                 bool with_data = true) {
    this->send_action_response_json_(
        action_call_id, success, error_message,
        [](void *ctx, JsonObject root) { (*static_cast<std::remove_reference_t<F> *>(ctx))(root); },
        const_cast<void *>(static_cast<const void *>(std::addressof(build))), with_data);
  }
#else
  void send_action_response(uint32_t action_call_id, bool success, StringRef error_message);
#endif  // USE_API_USER_DEFINED_ACTION_RESPONSES_JSON
#endif  // USE_API_USER_DEFINED_ACTION_RESPONSES
#endif
#ifdef USE_HOMEASSISTANT_TIME
  void request_time();
#endif

#ifdef USE_EVENT
  void on_event(event::Event *obj);
#endif
#ifdef USE_ZWAVE_PROXY
  void on_zwave_proxy_request(const ZWaveProxyRequest &msg);
#endif
#ifdef USE_SERIAL_PROXY_USB_IDENTITY
  /// Tell every subscribed client that a serial proxy port's identity changed
  void send_serial_proxy_identity(const SerialProxyIdentity &msg);
#endif
#ifdef USE_IR_RF
  void send_infrared_rf_receive_event(uint32_t device_id, uint32_t key, std::span<const int32_t> timings);
#endif

  bool is_connected() const { return this->api_connection_count_ != 0; }
  bool is_connected_with_state_subscription() const;
  bool is_connected(bool state_subscription_only) const {
    return state_subscription_only ? this->is_connected_with_state_subscription() : this->is_connected();
  }
  bool is_shutting_down() const { return this->shutting_down_; }

  // Range-for view over the populated slice [0, api_connection_count_). Read-only with respect
  // to ownership; callers get `const unique_ptr&` so they can invoke non-const methods on the
  // APIConnection but cannot reset/move the slot and break the count invariant.
  using APIConnectionPtr = std::unique_ptr<APIConnection>;
  class ActiveClientsView {
    const APIConnectionPtr *begin_;
    const APIConnectionPtr *end_;

   public:
    ActiveClientsView(const APIConnectionPtr *b, const APIConnectionPtr *e) : begin_(b), end_(e) {}
    const APIConnectionPtr *begin() const { return this->begin_; }
    const APIConnectionPtr *end() const { return this->end_; }
  };
  ESPHOME_ALWAYS_INLINE ActiveClientsView active_clients() const {
    return {this->clients_.data(), this->clients_.data() + this->api_connection_count_};
  }

#ifdef USE_API_HOMEASSISTANT_STATES
  struct HomeAssistantStateSubscription {
    const char *entity_id;  // Flash, a wizard input buffer, or the strings of an owned subscription
    const char *attribute;  // nullptr means no attribute
    Callback<void(StringRef)> callback;
    bool once;
    // strlen(entity_id), plus ENTITY_ID_LEN_DONE while a get is inactive, so a state is matched without measuring
    // every entry; Home Assistant ids are at most 255 bytes
    uint16_t entity_id_len;
    // A get is inactive from registration, a new entity id, the start of each pass and its callback, until the next
    // successful send, so a reply to another subscription cannot call it first
    static constexpr uint16_t ENTITY_ID_LEN_DONE = 1 << 15;
    static constexpr uint16_t unsent_entity_id_len(size_t len, bool once) {
      return static_cast<uint16_t>(len) | static_cast<uint16_t>(once) * ENTITY_ID_LEN_DONE;
    }
    /// Make a get inactive; no effect on a plain subscription
    void mark_done() { this->entity_id_len |= static_cast<uint16_t>(this->once) * ENTITY_ID_LEN_DONE; }
    /// After a successful send: a get takes one state
    void mark_sent() { this->entity_id_len &= ~ENTITY_ID_LEN_DONE; }
  };
  // The extra list is grown with a byte copy
  static_assert(std::is_trivially_copyable_v<HomeAssistantStateSubscription>);

  /// For internal components: entity_id and attribute must live as long as the server.
  /// A [this] lambda is stored inline, without std::function or heap.
  template<typename F> void subscribe_home_assistant_state(const char *entity_id, const char *attribute, F &&f) {
    this->add_state_subscription_(entity_id, attribute, Callback<void(StringRef)>::create(std::forward<F>(f)), false);
  }
  template<typename F> void get_home_assistant_state(const char *entity_id, const char *attribute, F &&f) {
    this->add_state_subscription_(entity_id, attribute, Callback<void(StringRef)>::create(std::forward<F>(f)), true);
  }

  // std::string overloads (for custom_api_device.h); the strings and callback are copied to the heap
  void subscribe_home_assistant_state(std::string entity_id, optional<std::string> attribute,
                                      std::function<void(StringRef)> &&f);
  void get_home_assistant_state(std::string entity_id, optional<std::string> attribute,
                                std::function<void(StringRef)> &&f);

  // Legacy std::string overload (for custom_api_device.h - converts StringRef to std::string for callback)
  void subscribe_home_assistant_state(std::string entity_id, optional<std::string> attribute,
                                      std::function<void(const std::string &)> &&f);
  void get_home_assistant_state(std::string entity_id, optional<std::string> attribute,
                                std::function<void(const std::string &)> &&f);

  /// Call every subscription that matches a state from Home Assistant; state must be null-terminated
  ESPHOME_ALWAYS_INLINE void dispatch_home_assistant_state(const HomeAssistantStateResponse &msg) {
    // Counted subscriptions first, then the extra ones
    bool extra = this->state_sub_list_(false).empty();
    for (;; extra = true) {
      std::span<HomeAssistantStateSubscription> subs = this->state_sub_list_(extra);
      for (auto *it = subs.data(), *end = it + subs.size(); it != end; ++it) {
        // A subscription without an attribute only takes states without one
        // The stored length rejects most entries without reading the entity id
        if (msg.entity_id.size() != it->entity_id_len ||
            memcmp(msg.entity_id.c_str(), it->entity_id, it->entity_id_len) != 0 ||
            (it->attribute != nullptr ? msg.attribute != it->attribute : !msg.attribute.empty()))
          continue;
        const size_t pos = it - subs.data();
        // Marked before the call, which may move the list
        it->mark_done();
        it->callback.call(msg.state);
        // A callback may subscribe, which can move or grow the list
        subs = this->state_sub_list_(extra);
        it = subs.data() + pos;
        end = subs.data() + subs.size();
      }
      if (extra)
        return;
    }
  }
  /// The subscription at index in the order they are sent, or nullptr past the last one.
  /// Adding a subscription can move the list, so do not keep the pointer across one.
  HomeAssistantStateSubscription *get_state_sub(size_t index);
  /// Make every get inactive until it is sent again, when a client starts a pass of sending the subscriptions:
  /// a get sent on an earlier connection may never have been answered.
  void disarm_state_gets();
#ifdef USE_API_WIZARD_LINKED_INPUTS
  /// Measure again the subscriptions whose entity id is this buffer, after the wizard wrote a new id into it.
  void update_state_subscription_entity_id(const char *entity_id);
#endif
#ifdef USE_API_HOMEASSISTANT_IMPORTS
  // Generated: subscribes the imported Home Assistant entities, and prints their dumps
  HUB_PUBLISHER(homeassistant_subscribe)
  HUB_PUBLISHER(homeassistant_dump)
#endif
#endif
#ifdef USE_API_USER_DEFINED_ACTIONS
  const std::vector<UserServiceDescriptor *> &get_user_services() const { return this->user_services_; }
#endif

#if defined(USE_API_CLIENT_CONNECTED_TRIGGER) || defined(USE_API_CLIENT_DISCONNECTED_TRIGGER) || \
    defined(USE_API_CLIENT_SYNCED_TRIGGER)
  /// Called with the client name and address, which are only valid during the call
  using ClientCallback = Callback<void(StringRef, StringRef)>;
#endif
#ifdef USE_API_CLIENT_CONNECTED_TRIGGER
  template<typename F> void set_on_client_connected_callback(F &&callback) {
    this->client_connected_callback_ = ClientCallback::create(std::forward<F>(callback));
  }
  const ClientCallback &get_client_connected_callback() const { return this->client_connected_callback_; }
#endif
#ifdef USE_API_CLIENT_DISCONNECTED_TRIGGER
  template<typename F> void set_on_client_disconnected_callback(F &&callback) {
    this->client_disconnected_callback_ = ClientCallback::create(std::forward<F>(callback));
  }
#endif
#ifdef USE_API_CLIENT_SYNCED_TRIGGER
  template<typename F> void set_on_client_synced_callback(F &&callback) {
    this->client_synced_callback_ = ClientCallback::create(std::forward<F>(callback));
  }
  const ClientCallback &get_client_synced_callback() const { return this->client_synced_callback_; }
#endif

 protected:
  /// Sends an entity's state to every client subscribed to states; shared by all on_*_update() callbacks
  void on_entity_state_(EntityBase &obj, uint16_t message_type, uint8_t estimated_size);
  void send_entity_state_(EntityBase &obj, uint16_t message_type, uint8_t estimated_size);
  // A reference, so the cast to EntityBase needs no null check at each call site
  template<typename R, typename T> void on_state_(T *obj) {
    this->on_entity_state_(*obj, R::MESSAGE_TYPE, R::ESTIMATED_SIZE);
  }
#ifdef USE_API_USER_DEFINED_ACTION_RESPONSES_JSON
  void send_action_response_json_(uint32_t action_call_id, bool success, StringRef error_message,
                                  void (*build)(void *ctx, JsonObject root), void *ctx, bool with_data);
#endif
  // Accept incoming socket connections. Only called when socket has pending connections.
  void __attribute__((noinline)) accept_new_connections_();
  /// Takes the socket into a new connection and starts it; callers must have
  /// checked at_client_limit_() first
  APIConnection *add_client_(std::unique_ptr<socket::Socket> sock);
  bool at_client_limit_() const { return this->api_connection_count_ >= MAX_API_CONNECTIONS; }
#ifdef USE_API_OUTGOING_CONNECTION
  // Returns the new connection, or nullptr (socket dropped) when at the limit
  APIConnection *add_outgoing_client_(std::unique_ptr<socket::Socket> sock);
  bool has_outgoing_target_client_() const { return this->outgoing_target_count_ != 0; }
  friend class OutgoingConnectionManager;
#endif
  // Remove a disconnected client by index. Swaps with the last populated slot and resets it.
  void __attribute__((noinline)) remove_client_(uint8_t client_index);
#ifdef USE_API_IDLE_LOOP_OFF
  // Turns the loop off when nothing is pending, with a timeout for the next timed check
  void idle_loop_off_(uint32_t now);
#endif

#ifdef USE_PROVISIONING
  // True while a configured provisioning window is still pending (the device is
  // unprovisioned). Suppresses the reboot timeout and its warning so the device is
  // not auto-rebooted while waiting to be provisioned. False when no provisioning
  // window is configured.
  bool provisioning_pending_() const {
    return provisioning::global_provisioning_manager != nullptr &&
           provisioning::global_provisioning_manager->window_pending();
  }
#else
  bool provisioning_pending_() const { return false; }
#endif

#ifdef USE_API_NOISE
#ifndef USE_API_NOISE_PSK_FROM_YAML
  bool update_noise_psk_(const SavedNoisePsk &new_psk, const LogString *save_log_msg, const LogString *fail_log_msg,
                         bool make_active);
  // Load saved PSK from preferences and apply it. Returns true on success.
  bool load_and_apply_noise_psk_();
#endif  // USE_API_NOISE_PSK_FROM_YAML
#endif  // USE_API_NOISE
#ifdef USE_API_HOMEASSISTANT_STATES
  void add_state_subscription_(const char *entity_id, const char *attribute, Callback<void(StringRef)> callback,
                               bool once);
  void add_extra_state_subscription_(const HomeAssistantStateSubscription &sub);
  // The counted subscriptions (none without a count), or the extra ones
  ESPHOME_ALWAYS_INLINE std::span<HomeAssistantStateSubscription> state_sub_list_(bool extra) {
    if (extra)
      return {this->extra_state_subs_, this->extra_state_sub_count_};
#ifdef HOMEASSISTANT_STATE_SUBSCRIPTION_COUNT
    return this->state_subs_;
#else
    return {};
#endif
  }
#endif  // USE_API_HOMEASSISTANT_STATES
  // No explicit close() needed — listen sockets have no active connections on
  // failure/shutdown. Destructor handles fd cleanup (close or abort per platform).
  inline void destroy_socket_() {
    delete this->socket_;
    this->socket_ = nullptr;
  }
  /// Log the failure, drop the listen socket, and mark the component failed
  /// unless this build can still dial out
  void socket_failed_(const LogString *msg);
  // Pointers and pointer-like types first (4 bytes each)
  socket::ListenSocket *socket_{nullptr};
#ifdef USE_API_CLIENT_CONNECTED_TRIGGER
  ClientCallback client_connected_callback_;
#endif
#ifdef USE_API_CLIENT_DISCONNECTED_TRIGGER
  ClientCallback client_disconnected_callback_;
#endif
#ifdef USE_API_CLIENT_SYNCED_TRIGGER
  ClientCallback client_synced_callback_;
#endif

  // 4-byte aligned types
  uint32_t reboot_timeout_{900000};  // Keep in sync with DEFAULT_REBOOT_TIMEOUT in __init__.py
  uint32_t last_connected_{0};

  // Slots [0, api_connection_count_) are populated; trailing slots are always nullptr.
  std::array<APIConnectionPtr, MAX_API_CONNECTIONS> clients_{};
  // Vectors and strings (12 bytes each on 32-bit)
  // Shared proto write buffer for all connections.
  // Not pre-allocated: all send paths call prepare_first_message_buffer() which
  // reserves the exact needed size. Pre-allocating here would cause heap fragmentation
  // since the buffer would almost always reallocate on first use.
  APIBuffer shared_write_buffer_;
#ifdef USE_API_HOMEASSISTANT_STATES
#ifdef HOMEASSISTANT_STATE_SUBSCRIPTION_COUNT
  // The homeassistant entities' subscriptions, counted at build time
  StaticVector<HomeAssistantStateSubscription, HOMEASSISTANT_STATE_SUBSCRIPTION_COUNT> state_subs_;
#endif
  // Every other subscription (CustomAPIDevice, or beyond the count), sent after state_subs_. Grown to fit
  // during setup, never freed.
  HomeAssistantStateSubscription *extra_state_subs_{nullptr};
  uint16_t extra_state_sub_count_{0};
#endif
#ifdef USE_API_USER_DEFINED_ACTIONS
  std::vector<UserServiceDescriptor *> user_services_;
#ifdef USE_API_USER_DEFINED_ACTION_RESPONSES
  // Active action calls - supports concurrent calls from multiple clients
  // Uses server-generated action_call_id to avoid collisions when multiple clients use same call_id
  struct ActiveActionCall {
    uint32_t action_call_id;  // Server-generated unique ID (passed to actions)
    uint32_t client_call_id;  // Client's original call_id (used in response)
    APIConnection *connection;
  };
  std::vector<ActiveActionCall> active_action_calls_;
  uint32_t next_action_call_id_{1};  // Counter for generating unique action_call_ids
#endif                               // USE_API_USER_DEFINED_ACTION_RESPONSES
#endif
#ifdef USE_API_HOMEASSISTANT_ACTION_RESPONSES
  struct PendingActionResponse {
    uint32_t call_id;
    bool sent;  // false: failed with "Not sent" by loop()
    ActionResponseCallback callback;
  };
  void fail_action_response_(uint32_t call_id, StringRef error_message);
  /// Fails the pending calls whose `sent` matches, in the order they were made.
  void fail_pending_action_responses_(bool sent, StringRef error_message);
  std::vector<PendingActionResponse> action_response_callbacks_;
  uint32_t action_response_call_id_{0};
#endif

  // Group smaller types together
  uint16_t port_{6053};        // Keep in sync with DEFAULT_PORT in __init__.py
  uint16_t batch_delay_{100};  // Keep in sync with DEFAULT_BATCH_DELAY in __init__.py
  uint8_t listen_backlog_{4};  // Keep in sync with DEFAULT_LISTEN_BACKLOG in __init__.py
  bool shutting_down_ = false;
#ifdef USE_API_HOMEASSISTANT_ACTION_RESPONSES
  bool action_response_unsent_{false};  // a pending call waits for its "Not sent"
#endif
  uint8_t api_connection_count_{0};
#ifdef USE_API_OUTGOING_CONNECTION
  // Connected clients whose hello declared them a dial-back target
  uint8_t outgoing_target_count_{0};
#endif
#if defined(USE_PROVISIONING) && defined(USE_API_NOISE)
  // Index assigned by the provisioning manager for reporting this transport's state.
  uint8_t provisioning_source_{0};
#endif

#ifdef USE_NOISE_SPARE_EPHEMERAL
  void refill_spare_ephemeral_();
#endif
#ifdef USE_API_NOISE
  noise::NoiseContext noise_ctx_;
#ifndef USE_API_NOISE_PSK_FROM_YAML
  SavedNoisePsk saved_psk_{};  // backs noise_ctx_ for a runtime provisioned key
#endif
  ESPPreferenceObject noise_pref_;
#endif  // USE_API_NOISE
#ifdef USE_API_OUTGOING_CONNECTION
  OutgoingConnectionManager outgoing_conn_;
#endif
};

extern APIServer *global_api_server;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

}  // namespace esphome::api
#endif
