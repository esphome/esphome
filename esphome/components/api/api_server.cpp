#include "api_server.h"
#ifdef USE_API
#include <cerrno>
#include <cinttypes>
#include <cstring>
#include "api_connection.h"
#include "api_connection_buffer.h"
#include "esphome/components/network/util.h"
#include "esphome/core/application.h"
#include "esphome/core/defines.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/util.h"
#include "esphome/core/version.h"
#ifdef USE_API_HOMEASSISTANT_SERVICES
#include "homeassistant_service.h"
#endif

#ifdef USE_LOGGER
#include "esphome/components/logger/logger.h"
#endif

#include <algorithm>
#include <utility>

#ifdef USE_API_IDLE_LOOP_OFF
#ifdef USE_WIFI
#include "esphome/components/wifi/wifi_component.h"
#endif
#ifdef USE_ETHERNET
#include "esphome/components/ethernet/ethernet_component.h"
#endif
#ifdef USE_OPENTHREAD
#include "esphome/components/openthread/openthread.h"
#endif
#endif

namespace esphome::api {

ESPHOME_LOG_TAG(TAG, "api");

// APIServer
APIServer *global_api_server = nullptr;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

#ifdef USE_API_NOISE
static constexpr uint32_t NOISE_PSK_PREF_HASH = 88491486UL;
#endif

#if defined(USE_API_NOISE) && defined(USE_OTA_ENCRYPTION_PROVISIONED)
bool load_saved_noise_psk(noise::psk_t &out) {
  SavedNoisePsk saved;
#ifdef USE_PREFERENCE_KEY_LOOKUP
  const bool loaded =
      global_preferences->load_from_key(NOISE_PSK_PREF_HASH, reinterpret_cast<uint8_t *>(&saved), sizeof(saved));
#else
  // Slot backends need the reservation walk; it only lands on the record when the reservations before
  // it match a normal boot, otherwise the type checked checksum fails the load
  const bool loaded = global_preferences->make_preference<SavedNoisePsk>(NOISE_PSK_PREF_HASH, true).load(&saved);
#endif
  // The all-zeros record means no key
  if (!loaded || noise::NoiseContext::is_all_zeros(saved.psk))
    return false;
  out = saved.psk;
  return true;
}
#endif

APIServer::APIServer() { global_api_server = this; }

void APIServer::socket_failed_(const LogString *msg) {
  ESP_LOGW(TAG, "Socket %s: errno %d", LOG_STR_ARG(msg), errno);
  this->socket_.close();
#ifdef USE_API_OUTGOING_CONNECTION
  // Dial-out needs no listener; degrade instead of stopping the component
  this->status_set_error(LOG_STR("listen socket failed"));
#else
  this->mark_failed();
#endif
}

void APIServer::setup() {
#ifdef USE_API_IDLE_LOOP_OFF
  // loop() drops the clients when the network is lost and refills the spare key when it is back
  [[maybe_unused]] auto wake = [this](auto &&...) { this->enable_loop(); };
#ifdef USE_WIFI
  wifi::global_wifi_component->add_connect_state_callback(wake);
#endif
#ifdef USE_ETHERNET
  ethernet::global_eth_component->add_connect_state_callback(wake);
#endif
#ifdef USE_OPENTHREAD
  openthread::global_openthread_component->add_connect_state_callback(wake);
#endif
#endif
#ifdef USE_API_HOMEASSISTANT_IMPORTS
  subscribe_homeassistant_imports();
#endif
#ifdef USE_API_NOISE
  // Always reserve the slot: flash preferences are positional on esp8266, so
  // a yaml key build must keep the layout of a runtime key build
  this->noise_pref_ = global_preferences->make_preference<SavedNoisePsk>(NOISE_PSK_PREF_HASH, true);
#ifndef USE_API_NOISE_PSK_FROM_YAML
  // A cleared record loads fine but holds no key
  if (this->load_and_apply_noise_psk_() && this->noise_ctx_.has_psk()) {
    ESP_LOGD(TAG, "Loaded saved Noise PSK");
  }
#endif
#endif

#ifdef USE_LOGGER
  if (logger::global_logger != nullptr) {
    logger::global_logger->add_log_callback(bind_method<&APIServer::on_log>(this));
  }
#endif

#ifdef USE_CAMERA
  if (camera::Camera::instance() != nullptr && !camera::Camera::instance()->is_internal()) {
    camera::Camera::instance()->add_listener(this);
  }
#endif

  // Initialize last_connected_ for reboot timeout tracking
  this->last_connected_ = App.get_loop_component_start_time();
#if defined(USE_PROVISIONING) && defined(USE_API_NOISE)
  // Register with the provisioning manager (provisioning:) as a source and
  // report our current state (provisioned == an encryption key is set). When the
  // window closes, disconnect any client still attempting to provision so it learns
  // the reason. The manager owns the timeout, window state and on_timeout automation.
  if (provisioning::global_provisioning_manager != nullptr) {
    this->provisioning_source_ = provisioning::global_provisioning_manager->register_source();
    provisioning::global_provisioning_manager->set_source_provisioned(this->provisioning_source_,
                                                                      this->noise_ctx_.has_psk());
    provisioning::global_provisioning_manager->add_on_closed_callback([this]() {
      for (auto &c : this->active_clients()) {
        DisconnectRequest req;
        req.reason = enums::DISCONNECT_REASON_PROVISIONING_CLOSED;
        // Best-effort: if the send buffer is full the reason is dropped, but the
        // client still learns the window is closed when it reconnects (rejected at
        // hello) or via the socket close.
        if (!c->send_message(req)) {
          API_LOG_MSG_DROPPED(TAG, "Disconnect request");
        }
        // Close it even if the client ignores the request
        c->flags_.next_close = true;
      }
#ifdef USE_API_IDLE_LOOP_OFF
      this->enable_loop();
#endif
    });
  }
#endif
  // Set warning status if reboot timeout is enabled (suppressed while provisioning
  // is pending so the device waits to be onboarded instead of rebooting).
  if (this->reboot_timeout_ != 0 && !this->provisioning_pending_()) {
    this->status_set_warning(LOG_STR("waiting for client connection"));
  }
#ifdef USE_API_OUTGOING_CONNECTION
  this->outgoing_conn_.setup();
#endif

  // Listener last: on failure socket_failed_() returns early, and an
  // outgoing_connection build keeps dialing out without one
  // monitored for incoming connections
  if (!this->socket_.open(socket::IP_DOMAIN, SOCK_STREAM, 0, true)) {
    this->socket_failed_(LOG_STR("creation"));
    return;
  }
  int enable = 1;
  int err = this->socket_.setsockopt(SOL_SOCKET, SO_REUSEADDR, &enable, sizeof(int));
  if (err != 0) {
    ESP_LOGW(TAG, "Socket reuseaddr: errno %d", errno);
    // we can still continue
  }
  err = this->socket_.setblocking(false);
  if (err != 0) {
    this->socket_failed_(LOG_STR("nonblocking"));
    return;
  }

  struct sockaddr_storage server;

  socklen_t sl = socket::set_sockaddr_any((struct sockaddr *) &server, sizeof(server), this->port_);
  if (sl == 0) {
    this->socket_failed_(LOG_STR("set sockaddr"));
    return;
  }

  err = this->socket_.bind((struct sockaddr *) &server, sl);
  if (err != 0) {
    this->socket_failed_(LOG_STR("bind"));
    return;
  }

  err = this->socket_.listen(this->listen_backlog_);
  if (err != 0) {
    this->socket_failed_(LOG_STR("listen"));
  }
}

void APIServer::loop() {
  // Every branch that does work sets it; the loop turns off after a pass that did none
  [[maybe_unused]] bool did_work = false;
  // Accept new clients only if the socket exists and has incoming connections
  if (this->socket_.is_open() && this->socket_.ready()) {
    this->accept_new_connections_();
    did_work = true;
  }

#ifdef USE_API_HOMEASSISTANT_ACTION_RESPONSES
  if (this->action_response_unsent_) {
    // A retry from on_error that is dropped again sets it for the next pass
    this->action_response_unsent_ = false;
    this->fail_pending_action_responses_(false, StringRef("Not sent"));
    did_work = true;
  }
#endif

  const bool connected = network::is_connected();
#ifdef USE_API_PEER_CLOSE_DRAIN
  did_work |= this->drain_closed_sockets_(App.get_loop_component_start_time(), !connected);
#endif
#ifdef USE_NOISE_SPARE_EPHEMERAL
  if (connected && !noise::has_spare_ephemeral()) {
    this->refill_spare_ephemeral_();
    did_work = true;
  }
#endif

#ifdef USE_API_OUTGOING_CONNECTION
  if (!this->shutting_down_) {
    this->outgoing_conn_.loop(this);
  }
#endif

  if (this->api_connection_count_ == 0) {
    // Check reboot timeout - done in loop to avoid scheduler heap churn
    // (cancelled scheduler items sit in heap memory until their scheduled time).
    // Suppressed while a provisioning window is pending so the device waits to be
    // onboarded / reset instead of rebooting itself; resumes once provisioned.
    if (this->reboot_timeout_ != 0 && !this->provisioning_pending_()) {
      const uint32_t now = App.get_loop_component_start_time();
      if (now - this->last_connected_ > this->reboot_timeout_) {
        ESP_LOGE(TAG, "No clients; rebooting");
        App.reboot();
      }
    }
#ifndef USE_API_IDLE_LOOP_OFF
    return;  // nothing below runs without clients
#endif
  }

  // Process clients and remove disconnected ones in a single pass
  if (!connected) {
    // Network is down - disconnect all clients
    for (auto &client : this->active_clients()) {
#ifdef USE_API_LOOPBACK_CLIENTS
      // A client on the IPv4 loopback address, such as one bridged from a serial port, does not need the network
      if (client->flags_.loopback) {
        continue;
      }
#endif
      client->on_fatal_error();
      client->log_client_(ESPHOME_LOG_LEVEL_WARN, LOG_STR("Network down; disconnect"));
    }
    // Continue to process and clean up the clients below
  }

  uint8_t client_index = 0;
  while (client_index < this->api_connection_count_) {
    auto &client = this->clients_[client_index];

    // Common case: process active client
    if (!client->flags_.remove) {
      did_work |= client->loop();
    }
    // Handle disconnection promptly - close socket to free LWIP PCB
    // resources and prevent retransmit crashes on ESP8266.
    if (client->flags_.remove) {
      // Rare case: handle disconnection (don't increment - swapped element needs processing)
      this->remove_client_(client_index);
      did_work = true;
    } else {
      client_index++;
    }
  }
#ifdef USE_API_IDLE_LOOP_OFF
  // teardown() calls loop() every 1 ms with the scheduler stopped, so a wake timer per pass would pile up
  if (!did_work && !this->shutting_down_)
    this->idle_loop_off_(App.get_loop_component_start_time());
#endif
}

#ifdef USE_API_IDLE_LOOP_OFF
void APIServer::idle_loop_off_(uint32_t now) {
  uint32_t wait_ms = UINT32_MAX;  // no timed check
  if (this->api_connection_count_ == 0 && this->reboot_timeout_ != 0) {
    // Provisioning can end without a wake, and an overdue deadline reboots on the next pass
    if (this->provisioning_pending_())
      return;
    const uint32_t elapsed = now - this->last_connected_;
    if (elapsed > this->reboot_timeout_)
      return;
    wait_ms = this->reboot_timeout_ - elapsed + 1;
  }
  for (auto &client : this->active_clients()) {
    const uint32_t client_ms = client->idle_ms_(now);
    if (client_ms == 0)
      return;
    wait_ms = std::min(wait_ms, client_ms);
  }
  // Self-keyed: every numeric id may be taken by an action call or the camera stream timer
  if (wait_ms != UINT32_MAX)
    App.scheduler.set_timeout(this, wait_ms, [this]() { this->enable_loop(); });
  this->disable_loop();
}

// Called from the LwIP TCP/IP task when a socket receives data
extern "C" void esphome_wake_api_component_any_context() {
  if (global_api_server != nullptr)
    global_api_server->enable_loop_soon_any_context();
}
#endif

#ifdef USE_NOISE_SPARE_EPHEMERAL
// An OTA handshake is not visible here and just pays the refill it triggered
void APIServer::refill_spare_ephemeral_() {
  const uint32_t now = App.get_loop_component_start_time();
  for (auto &client : this->active_clients()) {
    if (client->is_still_connecting(now)) {
      return;
    }
  }
  // Generating the key pair cannot be split across loop passes
  UnavoidableBlockingScope scope;
  noise::prepare_spare_ephemeral();
}
#endif

void APIServer::remove_client_(uint8_t client_index) {
  auto &client = this->clients_[client_index];

#ifdef USE_API_USER_DEFINED_ACTION_RESPONSES
  this->unregister_active_action_calls_for_connection(client.get());
#endif
  ESP_LOGV(TAG, "Remove connection %s", client->get_name());

#ifdef USE_API_CLIENT_DISCONNECTED_TRIGGER
  // Save client info before closing socket and removal for the trigger
  char client_name[CLIENT_INFO_NAME_MAX_LEN];
  memcpy(client_name, client->get_name(), sizeof(client_name));
  char peername[socket::SOCKADDR_STR_LEN];
  client->get_peername_to(peername);
#endif

  // Read before the swap-and-reset below destroys the connection
  const bool was_authenticated = client->is_authenticated();
#ifdef USE_UPDATE_CLIENT_CHECK
  // A checker leaving, or the swap below moving one, changes the order of checkers: a pending check asks from the
  // first again
  const uint8_t last = this->api_connection_count_ - 1;
  if (client->flags_.update_checks || (client_index < last && this->clients_[last]->flags_.update_checks))
    this->update_checkers_moved_++;
#endif
#ifdef USE_API_OUTGOING_CONNECTION
  if (client->flags_.outgoing_connection_target) {
    this->outgoing_target_count_--;
  }
  this->outgoing_conn_.on_client_removed(client.get(), was_authenticated);
#endif

  // Close socket now (was deferred from on_fatal_error to allow getpeername)
  // A client dropped on an error after login is reset, which frees its unsent and unacknowledged data at once; a FIN
  // would keep it waiting for ACKs that may never come. Before login a plain close keeps a refusal's reason readable.
  bool abort = was_authenticated && !client->flags_.next_close;
#ifdef USE_API_PEER_CLOSE_DRAIN
  // A client that closed first: a plain close once acknowledged, else its socket waits in a drain slot, else a reset.
  // A held socket leaves the helper closed, so the close below does nothing
  if (client->flags_.peer_closed && !this->shutting_down_ && !client->helper_->all_sent_acked())
    abort = !this->hold_for_drain_(*client->helper_, App.get_loop_component_start_time());
#endif
  client->helper_->close(abort);

  // Swap-and-reset: move the removed client to the trailing slot and null it out so slots
  // [api_connection_count_, N) remain nullptr.
  const uint8_t last_index = this->api_connection_count_ - 1;
  if (client_index < last_index) {
    std::swap(this->clients_[client_index], this->clients_[last_index]);
  }
  // Drop the count before resetting the slot. reset() runs ~APIConnection(), which can reenter the
  // server (e.g. voice_assistant unsubscribes in its disconnect trigger, publishing entity state ->
  // on_*_update iterating active_clients()). Excluding the dying slot from the active range first
  // keeps that reentrant iteration from dereferencing the now-null slot.
  this->api_connection_count_--;
  this->clients_[last_index].reset();

#ifdef USE_API_HOMEASSISTANT_ACTION_RESPONSES
  // No client is left that could answer the pending action calls, so they fail
  bool has_subscriber = false;
  for (auto &other : this->active_clients())
    has_subscriber |= other->flags_.service_call_subscription;
  // Calls that were never sent keep their "Not sent" from loop()
  if (!has_subscriber)
    this->fail_pending_action_responses_(true, StringRef("Disconnected"));
#endif

  // Last client disconnected - set warning and start tracking for reboot timeout
  // (suppressed while provisioning is pending - see loop()).
  // Refresh on every authenticated removal, not just the last one, so an
  // unauthenticated straggler removed later (e.g. a port scan, or a dial to
  // a host that accepts TCP but never speaks the API) cannot discard a
  // healthy session's timestamp and trigger a spurious reboot
  if (was_authenticated) {
    this->last_connected_ = App.get_loop_component_start_time();
  }
  if (this->api_connection_count_ == 0 && this->reboot_timeout_ != 0 && !this->provisioning_pending_()) {
    this->status_set_warning(LOG_STR("waiting for client connection"));
  }

#ifdef USE_API_CLIENT_DISCONNECTED_TRIGGER
  // Fire trigger after client is removed so api.connected reflects the true state
  this->client_disconnected_callback_.call(StringRef(client_name), StringRef(peername));
#endif
}

void __attribute__((flatten)) APIServer::accept_new_connections_() {
  while (true) {
    struct sockaddr_storage source_addr;
    socklen_t addr_len = sizeof(source_addr);

    auto sock = this->socket_.accept_loop_monitored((struct sockaddr *) &source_addr, &addr_len);
    if (!sock) {
#ifdef USE_API_PEER_CLOSE_DRAIN
      // Out of sockets: the draining ones give theirs back, so the client's retry gets in
      if (errno == ENFILE)
        this->drain_closed_sockets_(App.get_loop_component_start_time(), true);
#endif
      break;
    }

    char peername[socket::SOCKADDR_STR_LEN];
    sock->getpeername_to(peername);

    // Check if we're at the connection limit
    if (this->at_client_limit_()) {
      ESP_LOGW(TAG, "Max connections (%d), rejecting %s", MAX_API_CONNECTIONS, peername);
      // Immediately close - socket destructor will handle cleanup
      sock.reset();
      continue;
    }

    ESP_LOGD(TAG, "Accept %s", peername);

#ifdef USE_API_LOOPBACK_CLIENTS
    uint32_t ipv4;
    this->add_client_(std::move(sock))->flags_.loopback =
        socket::sockaddr_to_ipv4((struct sockaddr *) &source_addr, &ipv4) && (ntohl(ipv4) >> 24) == 127;
#else
    this->add_client_(std::move(sock));
#endif
  }
}

APIConnection *APIServer::add_client_(std::unique_ptr<socket::Socket> sock) {
  auto *conn = new APIConnection(std::move(sock), this);  // NOLINT(cppcoreguidelines-owning-memory)
  this->clients_[this->api_connection_count_++].reset(conn);
  conn->start();

  // First client connected - clear warning. The reboot watchdog timestamp is
  // refreshed when an authenticated client is removed (see remove_client_),
  // never on bare TCP connects.
  if (this->api_connection_count_ == 1 && this->reboot_timeout_ != 0 && !this->provisioning_pending_()) {
    this->status_clear_warning();
  }
  return conn;
}

#ifdef USE_API_OUTGOING_CONNECTION
APIConnection *APIServer::add_outgoing_client_(std::unique_ptr<socket::Socket> sock) {
  // Re-check at the handoff: inbound clients may have taken the last slot and
  // the PSK may have been cleared since the dial started (mark_outgoing()
  // needs the noise helper)
  const bool at_limit = this->at_client_limit_();
  if (at_limit || !this->noise_ctx_.has_psk()) {
    ESP_LOGW(TAG, "Dropping outgoing connection (%s)",
             at_limit ? LOG_STR_LITERAL("max connections") : LOG_STR_LITERAL("no key"));
    return nullptr;
  }
  auto *conn = this->add_client_(std::move(sock));
  // After start(): sends our server hello first so the peer can pick the key
  conn->mark_outgoing();
  return conn;
}

void APIServer::on_outgoing_target_client(APIConnection *conn) {
  this->outgoing_target_count_++;
  this->outgoing_conn_.on_target_client(conn);
}
#endif

void APIServer::dump_config() {
  char addr_buf[network::USE_ADDRESS_BUFFER_SIZE];
  ESP_LOGCONFIG(TAG,
                "Server:\n"
                "  Address: %s:%u\n"
                "  Listen backlog: %u\n"
                "  Max connections: %u",
                network::get_use_address_to(addr_buf), this->port_, this->listen_backlog_, MAX_API_CONNECTIONS);
#ifdef USE_API_NOISE
  ESP_LOGCONFIG(TAG, "  Noise encryption: %s", YESNO(this->noise_ctx_.has_psk()));
  if (!this->noise_ctx_.has_psk()) {
    ESP_LOGCONFIG(TAG, "  Supports encryption: YES");
  }
#else
  ESP_LOGCONFIG(TAG, "  Noise encryption: NO");
#endif
#ifdef USE_API_OUTGOING_CONNECTION
  this->outgoing_conn_.dump_config();
#endif
#ifdef USE_API_HOMEASSISTANT_IMPORTS
  dump_homeassistant_imports();
#endif
}

// The checks stay apart from the loop so a publish with no client builds no stack frame
void APIServer::on_entity_state_(EntityBase &obj, uint16_t message_type, uint8_t estimated_size) {
  if (!obj.is_internal() && this->api_connection_count_ != 0)
    this->send_entity_state_(obj, message_type, estimated_size);
}
void __attribute__((noinline)) APIServer::send_entity_state_(EntityBase &obj, uint16_t message_type,
                                                             uint8_t estimated_size) {
  for (auto &c : this->active_clients()) {
    if (c->flags_.state_subscription)
      c->send_message_smart_(&obj, message_type, estimated_size);
  }
}

#ifdef USE_EVENT
void APIServer::on_event(event::Event *obj) {
  if (obj->is_internal())
    return;
  for (auto &c : this->active_clients()) {
    if (c->flags_.state_subscription)
      c->send_event(obj);
  }
}
#endif

#ifdef USE_ZWAVE_PROXY
void APIServer::on_zwave_proxy_request(const ZWaveProxyRequest &msg) {
  // We could add code to manage a second subscription type, but, since this message type is
  //  very infrequent and small, we simply send it to all clients
  for (auto &c : this->active_clients()) {
    if (!c->send_message(msg)) {
      API_LOG_MSG_DROPPED(TAG, "Home ID notification");
    }
  }
}
#endif

#ifdef USE_SERIAL_PROXY_USB_IDENTITY
void APIServer::send_serial_proxy_identity(const SerialProxyIdentity &msg) {
  for (auto &c : this->active_clients()) {
    if (c->flags_.serial_proxy_identity_subscription)
      c->send_serial_proxy_identity(msg);
  }
}
#endif

#ifdef USE_IR_RF
void APIServer::send_infrared_rf_receive_event([[maybe_unused]] uint32_t device_id, uint32_t key,
                                               std::span<const int32_t> timings) {
  InfraredRFReceiveEvent resp{};
#ifdef USE_DEVICES
  resp.device_id = device_id;
#endif
  resp.key = key;
  resp.timings = &timings;

  for (auto &c : this->active_clients())
    c->send_infrared_rf_receive_event(resp);
}

#endif

#ifdef USE_API_HOMEASSISTANT_SERVICES
bool APIServer::send_homeassistant_action(const HomeassistantActionRequest &call) {
  bool has_subscriber = false;
  bool sent = false;
  for (auto &client : this->active_clients()) {
    if (!client->flags_.service_call_subscription)
      continue;
    has_subscriber = true;
    sent |= client->send_homeassistant_action(call);
  }
  if (!has_subscriber) {
    // Home Assistant subscribes to actions shortly *after* authenticating, so actions
    // fired right at connection time (on_client_connected, on_time_sync, ...) can
    // arrive before the subscription and are lost - warn instead of failing silently.
    ESP_LOGW(TAG, "Home Assistant %s '%.*s' dropped; %s",
             call.is_event ? LOG_STR_LITERAL("event") : LOG_STR_LITERAL("action"),
             static_cast<int>(call.service.size()), call.service.empty() ? "" : call.service.progmem_ptr(),
             this->is_connected() ? LOG_STR_LITERAL("client has not subscribed to actions (yet)")
                                  : LOG_STR_LITERAL("no client connected"));
  }
  return sent;
}
#ifdef USE_API_HOMEASSISTANT_ACTION_RESPONSES
void APIServer::register_action_response_callback(uint32_t call_id, bool sent, ActionResponseCallback callback) {
  this->action_response_callbacks_.push_back({call_id, sent, std::move(callback)});
  // Failed on the next loop pass, so an on_error that sends the action again does not recurse
  if (!sent) {
    this->action_response_unsent_ = true;
#ifdef USE_API_IDLE_LOOP_OFF
    this->enable_loop();
#endif
  }
}

void APIServer::fail_pending_action_responses_(bool sent, StringRef error_message) {
  auto &pending = this->action_response_callbacks_;
  // Only the calls pending now: one an on_error starts is added behind them
  for (size_t i = 0, n = pending.size(); i < n && i < pending.size();) {
    if (pending[i].sent == sent) {
      this->fail_action_response_(pending[i].call_id, error_message);  // erases entry i
      n--;
    } else {
      i++;
    }
  }
}

void APIServer::fail_action_response_(uint32_t call_id, StringRef error_message) {
#ifdef USE_API_HOMEASSISTANT_ACTION_RESPONSES_JSON
  this->handle_action_response(call_id, false, error_message, nullptr, 0);
#else
  this->handle_action_response(call_id, false, error_message);
#endif
}

#ifdef USE_API_HOMEASSISTANT_ACTION_RESPONSES_JSON
void APIServer::handle_action_response(uint32_t call_id, bool success, StringRef error_message,
                                       const uint8_t *response_data, size_t response_data_len) {
#else
void APIServer::handle_action_response(uint32_t call_id, bool success, StringRef error_message) {
#endif
  for (auto it = this->action_response_callbacks_.begin(); it != this->action_response_callbacks_.end(); ++it) {
    if (it->call_id == call_id) {
      auto callback = std::move(it->callback);
      this->action_response_callbacks_.erase(it);
#ifdef USE_API_HOMEASSISTANT_ACTION_RESPONSES_JSON
      ActionResponse response(success, error_message, response_data, response_data_len);
#else
      ActionResponse response(success, error_message);
#endif
      callback(response);
      return;
    }
  }
}
#endif  // USE_API_HOMEASSISTANT_ACTION_RESPONSES
#endif  // USE_API_HOMEASSISTANT_SERVICES

#ifdef USE_API_HOMEASSISTANT_STATES
void APIServer::add_state_subscription_(const char *entity_id, const char *attribute,
                                        Callback<void(StringRef)> callback, bool once) {
  const HomeAssistantStateSubscription sub{
      entity_id, attribute, callback, once,
      HomeAssistantStateSubscription::unsent_entity_id_len(strlen(entity_id), once)};
#ifdef HOMEASSISTANT_STATE_SUBSCRIPTION_COUNT
  static constexpr size_t COUNTED_SLOTS = HOMEASSISTANT_STATE_SUBSCRIPTION_COUNT;
  if (this->state_subs_.size() < COUNTED_SLOTS) {
    this->state_subs_.push_back(sub);
    return;
  }
#endif
  this->add_extra_state_subscription_(sub);
}

void APIServer::add_extra_state_subscription_(const HomeAssistantStateSubscription &sub) {
  uint16_t capacity;
  this->extra_state_subs_ = static_cast<HomeAssistantStateSubscription *>(callback_manager_grow(
      this->extra_state_subs_, this->extra_state_sub_count_, capacity, sizeof(HomeAssistantStateSubscription)));
  this->extra_state_subs_[this->extra_state_sub_count_++] = sub;
}

// Strings and callback of a std::string subscription; never freed, so the record's pointers stay valid
struct OwnedStateSubscription {
  std::string entity_id;
  std::string attribute;
  std::function<void(StringRef)> callback;
};

static APIServer::HomeAssistantStateSubscription make_owned_state_subscription(std::string entity_id,
                                                                               optional<std::string> attribute,
                                                                               std::function<void(StringRef)> &&f,
                                                                               bool once) {
  // NOLINTNEXTLINE(cppcoreguidelines-owning-memory)
  auto *owned = new OwnedStateSubscription{std::move(entity_id),
                                           attribute.has_value() ? std::move(*attribute) : std::string(), std::move(f)};
  return {owned->entity_id.c_str(), attribute.has_value() ? owned->attribute.c_str() : nullptr,
          Callback<void(StringRef)>::create([owned](StringRef state) { owned->callback(state); }), once,
          APIServer::HomeAssistantStateSubscription::unsent_entity_id_len(owned->entity_id.size(), once)};
}

// Not in state_subs_: its slots are counted for the homeassistant entities
void APIServer::subscribe_home_assistant_state(std::string entity_id, optional<std::string> attribute,
                                               std::function<void(StringRef)> &&f) {
  this->add_extra_state_subscription_(
      make_owned_state_subscription(std::move(entity_id), std::move(attribute), std::move(f), false));
}

void APIServer::get_home_assistant_state(std::string entity_id, optional<std::string> attribute,
                                         std::function<void(StringRef)> &&f) {
  this->add_extra_state_subscription_(
      make_owned_state_subscription(std::move(entity_id), std::move(attribute), std::move(f), true));
}

APIServer::HomeAssistantStateSubscription *APIServer::get_state_sub(size_t index) {
  std::span<HomeAssistantStateSubscription> counted = this->state_sub_list_(false);
  if (index < counted.size())
    return &counted[index];
  index -= counted.size();
  std::span<HomeAssistantStateSubscription> extra = this->state_sub_list_(true);
  return index < extra.size() ? &extra[index] : nullptr;
}

void APIServer::disarm_state_gets() {
  for (bool extra : {false, true}) {
    for (auto &sub : this->state_sub_list_(extra))
      sub.mark_done();
  }
}

#ifdef USE_API_WIZARD_LINKED_INPUTS
void APIServer::update_state_subscription_entity_id(const char *entity_id) {
  const size_t len = strlen(entity_id);
  auto update = [entity_id, len](HomeAssistantStateSubscription *it, HomeAssistantStateSubscription *end) {
    for (; it != end; ++it) {
      // A get waits for the resend of the new id, like a new subscription
      if (it->entity_id == entity_id)
        it->entity_id_len = HomeAssistantStateSubscription::unsent_entity_id_len(len, it->once);
    }
  };
#ifdef HOMEASSISTANT_STATE_SUBSCRIPTION_COUNT
  update(this->state_subs_.begin(), this->state_subs_.end());
#endif
  update(this->extra_state_subs_, this->extra_state_subs_ + this->extra_state_sub_count_);
}
#endif
#endif

#ifdef USE_API_NOISE
#ifndef USE_API_NOISE_PSK_FROM_YAML
bool APIServer::update_noise_psk_(const SavedNoisePsk &new_psk, const LogString *save_log_msg,
                                  const LogString *fail_log_msg, bool make_active) {
  if (!this->noise_pref_.save(&new_psk)) {
    ESP_LOGW(TAG, "%s", LOG_STR_ARG(fail_log_msg));
    return false;
  }
  if (!this->noise_pref_.sync()) {
    ESP_LOGW(TAG, "Failed to sync preferences");
    return false;
  }
  ESP_LOGD(TAG, "%s", LOG_STR_ARG(save_log_msg));
  if (make_active) {
    this->set_timeout(100, [this]() {
      // Re-read the PSK from preferences rather than capturing the 32-byte array
      // in the lambda (which would exceed std::function SBO and heap-allocate).
      if (!this->load_and_apply_noise_psk_()) {
        ESP_LOGW(TAG, "Failed to load saved PSK for activation");
        return;
      }
      ESP_LOGW(TAG, "Disconnecting all clients to reset PSK");
      for (auto &c : this->active_clients()) {
        DisconnectRequest req;
        if (!c->send_message(req)) {
          API_LOG_MSG_DROPPED(TAG, "Disconnect request");
        }
        // Force it: a session from before the key was active must not survive
        c->flags_.next_close = true;
      }
#ifdef USE_API_IDLE_LOOP_OFF
      this->enable_loop();
#endif
    });
  }
  return true;
}

bool APIServer::load_and_apply_noise_psk_() {
  // Load into a temp so a failed read cannot disturb the key in use
  SavedNoisePsk loaded{};
  if (!this->noise_pref_.load(&loaded))
    return false;
  this->saved_psk_ = loaded;
  // An unprovisioned device stores the reserved all-zeros key, which is no key
  const bool has_key = !noise::NoiseContext::is_all_zeros(this->saved_psk_.psk);
  this->noise_ctx_.set_psk(has_key ? this->saved_psk_.psk.data() : nullptr);
  return true;
}

bool APIServer::save_noise_psk(noise::psk_t psk, bool make_active) {
  if (this->saved_psk_.psk == psk) {
    ESP_LOGW(TAG, "New PSK matches old");
    return true;
  }

  SavedNoisePsk new_saved_psk{psk};
  bool result = this->update_noise_psk_(new_saved_psk, LOG_STR("Noise PSK saved"), LOG_STR("Failed to save Noise PSK"),
                                        make_active);
#ifdef USE_PROVISIONING
  // The device now has a key; report provisioned so the provisioning window is
  // satisfied and the reboot timeout resumes normal operation.
  if (result && provisioning::global_provisioning_manager != nullptr) {
    provisioning::global_provisioning_manager->set_source_provisioned(this->provisioning_source_, true);
  }
#endif
  return result;
}
bool APIServer::clear_noise_psk(bool make_active) {
  SavedNoisePsk empty_psk{};
  bool result = this->update_noise_psk_(empty_psk, LOG_STR("Noise PSK cleared"), LOG_STR("Failed to clear Noise PSK"),
                                        make_active);
#ifdef USE_PROVISIONING
  // The key was cleared; report unprovisioned so a subsequent reboot reopens the
  // provisioning window.
  if (result && provisioning::global_provisioning_manager != nullptr) {
    provisioning::global_provisioning_manager->set_source_provisioned(this->provisioning_source_, false);
  }
#endif
  return result;
}
#endif  // USE_API_NOISE_PSK_FROM_YAML
#endif

#ifdef USE_HOMEASSISTANT_TIME
void APIServer::request_time() {
  for (auto &client : this->active_clients()) {
    if (!client->flags_.remove && client->is_authenticated()) {
      client->send_time_request();
      return;  // Only request from one client to avoid clock conflicts
    }
  }
}
#endif

bool APIServer::is_connected_with_state_subscription() const {
  for (uint8_t i = 0; i < this->api_connection_count_; i++) {
    if (this->clients_[i]->flags_.state_subscription) {
      return true;
    }
  }
  return false;
}

#ifdef USE_LOGGER
void APIServer::on_log(uint8_t level, const char * /*tag*/, const char *message, size_t message_len) {
  if (this->shutting_down_) {
    // Don't try to send logs during shutdown
    // as it could result in a recursion and
    // we would be filling a buffer we are trying to clear
    return;
  }
  for (auto &c : this->active_clients()) {
    if (!c->flags_.remove && c->get_log_subscription_level() >= level)
      c->try_send_log_message(level, message, message_len);
  }
}
#endif

#ifdef USE_CAMERA
void APIServer::on_camera_image(const std::shared_ptr<camera::CameraImage> &image) {
  for (auto &c : this->active_clients()) {
    if (!c->flags_.remove)
      c->set_camera_state(image);
  }
}
#endif

// Kept out of api_connection.cpp so GCC inlines its send path as before
void APIConnection::send_shutdown_disconnect_() {
#ifndef USE_DEEP_SLEEP
  // Queued states first: Home Assistant mishandles states after DisconnectRequest (#22610).
  // Not with deep sleep: its entities stay available, and the disconnect must not wait on a slow link
  this->flags_.state_subscription = false;
  this->active_iterator_ = ActiveIterator::NONE;
  // process_batch_ first flushes any overflow without blocking; stop once the queue stops shrinking
  for (size_t left = this->deferred_batch_.size(); left != 0;) {
    this->process_batch_();
    const size_t now_left = this->deferred_batch_.size();
    if (now_left >= left)
      break;
    left = now_left;
  }
#endif
  DisconnectRequest req;
  if (!this->send_message(req)) {
    // tx buffer full: first in the queue, so a slow link still delivers it before the teardown timeout.
    // Due at once: teardown does not advance the cached loop time the batch_delay gate reads
    this->schedule_message_front_(nullptr, DisconnectRequest::MESSAGE_TYPE, DisconnectRequest::ESTIMATED_SIZE);
    this->make_batch_due_now_();
  }
}

void APIServer::on_shutdown() {
  this->shutting_down_ = true;

  // Close the listening socket to prevent new connections
  this->socket_.close();
#ifdef USE_API_OUTGOING_CONNECTION
  this->outgoing_conn_.on_shutdown();
#endif

  // Change batch delay to 5ms for quick flushing during shutdown
  this->batch_delay_ = 5;

  for (auto &c : this->active_clients())
    c->send_shutdown_disconnect_();
#ifdef USE_API_PEER_CLOSE_DRAIN
  this->drain_closed_sockets_(App.get_loop_component_start_time(), true);
#endif
}

#ifdef USE_API_PEER_CLOSE_DRAIN
bool APIServer::hold_for_drain_(APIFrameHelper &helper, uint32_t now) {
  for (auto &slot : this->draining_) {
    if (slot.socket == nullptr) {
      slot.socket = helper.release_socket();
      slot.since = now;
      return true;
    }
  }
  return false;
}

bool APIServer::drain_closed_sockets_(uint32_t now, bool reset_all) {
  bool pending = false;
  for (auto &slot : this->draining_) {
    if (slot.socket == nullptr)
      continue;
    if (reset_all || now - slot.since >= PEER_CLOSE_DRAIN_MS) {
      slot.socket->abort();
    } else if (!slot.socket->all_sent_acked()) {
      pending = true;
      continue;
    }
    slot.socket.reset();  // the destructor closes an acknowledged one
  }
  return pending;
}
#endif

bool APIServer::teardown() {
  // If network is disconnected, no point trying to flush buffers
  if (!network::is_connected()) {
    return true;
  }
  this->loop();

  // Return true only when all clients have been torn down
  return this->api_connection_count_ == 0;
}

#ifdef USE_API_USER_DEFINED_ACTION_RESPONSES
// Timeout for action calls - matches aioesphomeapi client timeout (default 30s)
// Can be overridden via USE_API_ACTION_CALL_TIMEOUT_MS define for testing
#ifndef USE_API_ACTION_CALL_TIMEOUT_MS
#define USE_API_ACTION_CALL_TIMEOUT_MS 30000  // NOLINT
#endif

uint32_t APIServer::register_active_action_call(uint32_t client_call_id, APIConnection *conn) {
  uint32_t action_call_id = this->next_action_call_id_++;
  // Handle wraparound (skip 0 as it means "no call")
  if (this->next_action_call_id_ == 0) {
    this->next_action_call_id_ = 1;
  }
  this->active_action_calls_.push_back({action_call_id, client_call_id, conn});

  // Schedule automatic cleanup after timeout (client will have given up by then)
  // Uses numeric ID overload to avoid heap allocation from str_sprintf
  this->set_timeout(action_call_id, USE_API_ACTION_CALL_TIMEOUT_MS, [this, action_call_id]() {
    ESP_LOGD(TAG, "Action call %" PRIu32 " timed out", action_call_id);
    this->unregister_active_action_call(action_call_id);
  });

  return action_call_id;
}

void APIServer::unregister_active_action_call(uint32_t action_call_id) {
  // Cancel the timeout for this action call (uses numeric ID overload)
  this->cancel_timeout(action_call_id);

  // Swap-and-pop is more efficient than remove_if for unordered vectors
  for (size_t i = 0; i < this->active_action_calls_.size(); i++) {
    if (this->active_action_calls_[i].action_call_id == action_call_id) {
      std::swap(this->active_action_calls_[i], this->active_action_calls_.back());
      this->active_action_calls_.pop_back();
      return;
    }
  }
}

void APIServer::unregister_active_action_calls_for_connection(APIConnection *conn) {
  // Remove all active action calls for disconnected connection using swap-and-pop
  for (size_t i = 0; i < this->active_action_calls_.size();) {
    if (this->active_action_calls_[i].connection == conn) {
      // Cancel the timeout for this action call (uses numeric ID overload)
      this->cancel_timeout(this->active_action_calls_[i].action_call_id);

      std::swap(this->active_action_calls_[i], this->active_action_calls_.back());
      this->active_action_calls_.pop_back();
      // Don't increment i - need to check the swapped element
    } else {
      i++;
    }
  }
}

#ifdef USE_API_USER_DEFINED_ACTION_RESPONSES_JSON
void APIServer::send_action_response(uint32_t action_call_id, bool success, StringRef error_message,
                                     const uint8_t *response_data, size_t response_data_len) {
#else
void APIServer::send_action_response(uint32_t action_call_id, bool success, StringRef error_message) {
#endif
  for (auto &call : this->active_action_calls_) {
    if (call.action_call_id == action_call_id) {
#ifdef USE_API_USER_DEFINED_ACTION_RESPONSES_JSON
      call.connection->send_execute_service_response(call.client_call_id, success, error_message, response_data,
                                                     response_data_len);
#else
      call.connection->send_execute_service_response(call.client_call_id, success, error_message);
#endif
      return;
    }
  }
  ESP_LOGW(TAG, "Cannot send response: no active call found for action_call_id %" PRIu32, action_call_id);
}
#ifdef USE_API_USER_DEFINED_ACTION_RESPONSES_JSON
void APIServer::send_action_response_json_(uint32_t action_call_id, bool success, StringRef error_message,
                                           void (*build)(void *ctx, JsonObject root), void *ctx, bool with_data) {
  if (!with_data) {
    this->send_action_response(action_call_id, success, error_message);
    return;
  }
  const auto json = json::build_json([build, ctx](JsonObject root) { build(ctx, root); });
  this->send_action_response(action_call_id, success, error_message, reinterpret_cast<const uint8_t *>(json.data()),
                             json.size());
}
#endif  // USE_API_USER_DEFINED_ACTION_RESPONSES_JSON
#endif  // USE_API_USER_DEFINED_ACTION_RESPONSES

#ifdef USE_UPDATE_CLIENT_CHECK
uint8_t APIServer::request_update_check(update::UpdateEntity *update, const char *manifest_url, uint8_t asked,
                                        bool want_summary, uint32_t request_id) {
  uint8_t order = 0;
  for (const auto &client : this->active_clients()) {
    if (client->is_update_checker() && order++ >= asked) {
      UpdateCheckRequest msg;
      msg.key = update->get_entity_key();
      msg.manifest_url = StringRef(manifest_url);
      msg.chip_family = ProgmemStringRef(ESPHOME_PSTR(ESPHOME_VARIANT), sizeof(ESPHOME_VARIANT) - 1);
      msg.want_summary = want_summary;
      msg.request_id = request_id;
#ifdef USE_DEVICES
      msg.device_id = update->get_device_id();
#endif
      return client->send_message(msg) ? order : order | UPDATE_CHECK_UNSENT;
    }
  }
  return 0;
}

void APIServer::set_update_checker(APIConnection *conn, bool checker) {
  if (conn->flags_.update_checks == checker)
    return;
  conn->flags_.update_checks = checker;
  // The checkers behind it change place: a pending check asks from the first again
  bool behind = false;
  for (const auto &client : this->active_clients()) {
    if (behind && client->flags_.update_checks) {
      this->update_checkers_moved_++;
      return;
    }
    behind = behind || client.get() == conn;
  }
}

uint8_t APIServer::update_checker_order(const APIConnection *conn) const {
  uint8_t order = 0;
  for (const auto &client : this->active_clients()) {
    if (client.get() == conn)
      break;
    order += client->is_update_checker();
  }
  return order;
}

bool APIServer::update_summary_needed() const {
#ifdef USE_UPDATE_SUMMARY
  return true;
#else
  // Dropped only while the one authenticated client is a checker, which gets them from its own check; other checkers
  // are not asked. With none connected, the next client may be one that reads them from the device.
  bool checker = false;
  for (const auto &client : this->active_clients()) {
    if (!client->flags_.authenticated)
      continue;
    if (checker || !client->flags_.update_checks)
      return true;
    checker = true;
  }
  return !checker;
#endif
}
#endif

}  // namespace esphome::api
#endif
