#include "mqtt_client.h"

#ifdef USE_MQTT

#include <utility>
#include "esphome/components/network/util.h"
#include "esphome/core/application.h"
#include "esphome/core/entity_base.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/progmem.h"
#include "esphome/core/version.h"
#ifdef USE_LOGGER
#include "esphome/components/logger/logger.h"
#endif
#include "lwip/dns.h"
#include "lwip/err.h"
#include "mqtt_component.h"
#include "mqtt_topic_match.h"

#ifdef USE_API
#include "esphome/components/api/api_server.h"
#endif
#ifdef USE_MQTT_SESSION_PERSISTENCE
#include "mqtt_subscription_fingerprint.h"
#ifdef USE_ESP8266
#include "esphome/core/preferences.h"
#elif defined(USE_ESP32)
#include <esp_attr.h>
#include <soc/soc_caps.h>
#include "esphome/core/preferences_rtc.h"
#endif
#endif
#ifdef USE_DASHBOARD_IMPORT
#include "esphome/components/dashboard_import/dashboard_import.h"
#endif

namespace esphome::mqtt {

ESPHOME_LOG_TAG(TAG, "mqtt");

// Maximum number of MQTT component resends per loop iteration.
// Limits work to avoid triggering the task watchdog on reconnect.
static constexpr uint8_t MAX_RESENDS_PER_LOOP = 8;
#ifdef USE_MQTT_SESSION_PERSISTENCE
static constexpr uint32_t SESSION_FINGERPRINT_HASH = fnv1a_hash("mqtt_session_fingerprint");
#ifdef USE_ESP8266
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
static ESPPreferenceObject s_session_fingerprint_pref;
#elif defined(USE_ESP32) && SOC_RTC_MEM_SUPPORTED
#define USE_MQTT_SESSION_FINGERPRINT_RTC_NOINIT
// Own 8 bytes rather than core's RTC preference pool, which would add 248 bytes of RTC RAM (usable memory on
// variants with RTC fast memory only). The fingerprint and its checksum; power-on garbage fails the checksum.
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
static RTC_NOINIT_ATTR uint32_t s_session_fingerprint[2];
#endif

// RTC memory where available; RAM only otherwise, so a reset resubscribes
static void load_session_fingerprint([[maybe_unused]] uint32_t *fingerprint) {
#ifdef USE_ESP8266
  s_session_fingerprint_pref = global_preferences->make_preference<uint32_t>(SESSION_FINGERPRINT_HASH, false);
  s_session_fingerprint_pref.load(fingerprint);
#elif defined(USE_MQTT_SESSION_FINGERPRINT_RTC_NOINIT)
  rtc_pref_decode(s_session_fingerprint, SESSION_FINGERPRINT_HASH, 1, reinterpret_cast<uint8_t *>(fingerprint),
                  sizeof(*fingerprint));
#endif
}

static void store_session_fingerprint([[maybe_unused]] const uint32_t *fingerprint) {
#ifdef USE_ESP8266
  s_session_fingerprint_pref.save(fingerprint);
#elif defined(USE_MQTT_SESSION_FINGERPRINT_RTC_NOINIT)
  rtc_pref_encode(s_session_fingerprint, SESSION_FINGERPRINT_HASH, 1, reinterpret_cast<const uint8_t *>(fingerprint),
                  sizeof(*fingerprint));
#endif
}
#endif

// Disconnect reason strings indexed by MQTTClientDisconnectReason enum (0-8)
PROGMEM_STRING_TABLE(MQTTDisconnectReasonStrings, "TCP disconnected", "Unacceptable Protocol Version",
                     "Identifier Rejected", "Server Unavailable", "Malformed Credentials", "Not Authorized",
                     "Not Enough Space", "TLS Bad Fingerprint", "DNS Resolve Error", "Unknown");

MQTTClientComponent::MQTTClientComponent() {
  global_mqtt_client = this;
  char mac_addr[MAC_ADDRESS_BUFFER_SIZE];
  get_mac_address_into_buffer(mac_addr);
  const StringRef &name = App.get_name();
  char client_id[MAX_NAME_WITH_SUFFIX_SIZE];
  size_t len = make_name_with_suffix_to(client_id, sizeof(client_id), name.c_str(), name.size(), '-', mac_addr,
                                        MAC_ADDRESS_BUFFER_SIZE - 1);
  this->credentials_.client_id.assign(client_id, len);
}

// Connection
// Room for "esphome/<kind>/<name>" with the longest kind, "discover"
static constexpr size_t ESPHOME_TOPIC_BUFFER_SIZE = sizeof("esphome/discover/") + ESPHOME_DEVICE_NAME_MAX_LEN;

static void format_esphome_topic(char (&topic)[ESPHOME_TOPIC_BUFFER_SIZE], const char *kind) {
  buf_append_printf(topic, sizeof(topic), 0, "esphome/%s/%s", kind, App.get_name().c_str());
}

void MQTTClientComponent::setup() {
  this->mqtt_backend_.set_on_message(
      [this](const char *topic, const char *payload, size_t len, size_t index, size_t total) {
        // total comes from the broker; reserving it unchecked can exhaust the heap
        const bool too_long = total > MQTT_MAX_PAYLOAD_SIZE;
        if (too_long && index == 0) {
          ESP_LOGW(TAG, "Dropped %zu byte message on '%s' (max %d)", total, topic, MQTT_MAX_PAYLOAD_SIZE);
        }
#ifdef MQTT_CLIENT_QUEUES_MESSAGES
        if (index == 0) {
          this->abandon_receiving_();  // one cut off by a disconnect (LibreTiny)
          if (!too_long)
            this->receiving_ = this->new_pending_message_(StringRef(topic), total);
        }
        if (this->receiving_ == nullptr)
          return;  // too long, too many waiting or out of memory: the message is dropped
        memcpy(this->receiving_->payload() + index, payload, len);
        if (len + index == total) {
          this->queue_message_(this->receiving_);
          this->receiving_ = nullptr;
        }
#else
    if (too_long)
      return;
    if (index == 0) {
      this->payload_buffer_.clear();
      this->payload_buffer_.reserve(total);
    }

    // append new payload, may contain incomplete MQTT message
    this->payload_buffer_.append(payload, len);

    // MQTT fully received
    if (len + index == total) {
      this->on_message(StringRef(topic), StringRef(this->payload_buffer_));
      this->payload_buffer_.clear();
    }
#endif
      });
  // AsyncMqttClient calls this from its TCP context; loop() logs it and runs the automations
  this->mqtt_backend_.set_on_disconnect([this](MQTTClientDisconnectReason reason) {
    // State first, so an automation that loop() runs for this reason is not overwritten
    if (this->state_ != MQTT_CLIENT_DISABLED)
      this->state_ = MQTT_CLIENT_DISCONNECTED;
    {
#ifdef MQTT_CLIENT_QUEUES_MESSAGES
      LockGuard guard{this->network_lock_};  // ESP32 reports it from the backend's loop(), so needs none
#endif
      this->disconnect_reason_ = static_cast<int8_t>(reason);
    }
#ifdef USE_ESP8266
    // A message cut off by the disconnect; this runs in the sys context that fills it. LibreTiny can call this from
    // the main loop while async_tcp fills it, so there the next message's first chunk frees it instead
    this->abandon_receiving_();
#endif
    // Run the on_disconnect automations without waiting for the next loop interval
    App.wake_loop_threadsafe();
  });
  // Always set, so a callback added after setup() still sees whether the session was kept
  this->mqtt_backend_.set_on_connect([this](bool session_present) {
    this->session_present_ = session_present;
#ifdef MQTT_CLIENT_QUEUES_MESSAGES
    // AsyncMqttClient delivers CONNACK and SUBACK in the same context, so the counter has one writer
    this->subacks_.reset();
#endif
  });
#ifdef MQTT_CLIENT_QUEUES_MESSAGES
  // Counted for subscribe pacing, and for the session fingerprint when that is on; a SUBACK can let the next
  // SUBSCRIBE go, so it wakes loop() even under a raised loop_interval
  this->mqtt_backend_.set_on_subscribe([this](uint16_t, uint8_t return_code) {
    this->subacks_.add(return_code);
    App.wake_loop_threadsafe();
  });
#endif
#ifdef USE_MQTT_SESSION_PERSISTENCE
  load_session_fingerprint(&this->session_fingerprint_);
#endif
#ifdef USE_LOGGER
  if (this->is_log_message_enabled() && logger::global_logger != nullptr) {
    logger::global_logger->add_log_callback(
        this, [](void *self, uint8_t level, const char *tag, const char *message, size_t message_len) {
          static_cast<MQTTClientComponent *>(self)->on_log(level, tag, message, message_len);
        });
#ifdef USE_MQTT_CRASH_LOG
    // `esphome logs` announces itself here, like an API client's log subscription, and the record stays
    // loggable until the next boot, so the offer does too. A log topic that drops errors would swallow the
    // replay, so it is not offered. The topic is rebuilt from the device name when needed, so nothing is
    // stored for it.
    this->crash_log_offered_ = logger::crash_log_pending() && this->log_level_ >= ESPHOME_LOG_LEVEL_ERROR;
#endif
  }
#endif

  if (this->is_discovery_ip_enabled()) {
    this->subscribe(
        static_topic("esphome/discover"), [this](StringRef topic, StringRef payload) { this->send_device_info_(); }, 2);

    static_assert(sizeof("esphome/ping/") + ESPHOME_DEVICE_NAME_MAX_LEN <= MQTT_DEFAULT_TOPIC_MAX_LEN);
    MQTTTopicSource ping_topic{[](const void *, std::span<char, MQTT_DEFAULT_TOPIC_MAX_LEN> buf) {
                                 size_t len = buf_append_printf(buf.data(), buf.size(), 0, "esphome/ping/%s",
                                                                App.get_name().c_str());
                                 return StringRef(buf.data(), len);
                               },
                               nullptr};
    this->subscribe(ping_topic, [this](StringRef topic, StringRef payload) { this->send_device_info_(); }, 2);
  }

  if (this->enable_on_boot_) {
    this->enable();
  }
}

void MQTTClientComponent::send_device_info_() {
  if (!this->is_connected() or !this->is_discovery_ip_enabled()) {
    return;
  }
  // Format topic on stack to avoid heap allocation
  char topic[ESPHOME_TOPIC_BUFFER_SIZE];
  format_esphome_topic(topic, "discover");

  // NOLINTBEGIN(clang-analyzer-cplusplus.NewDeleteLeaks) false positive with ArduinoJson
  this->publish_json(
      topic,
      [](JsonObject root) {
        uint8_t index = 0;
        for (auto &ip : network::get_ip_addresses()) {
          if (ip.is_set()) {
            char key[8];  // "ip" + up to 3 digits + null
            char ip_buf[network::IP_ADDRESS_BUFFER_SIZE];
            if (index == 0) {
              key[0] = 'i';
              key[1] = 'p';
              key[2] = '\0';
            } else {
              buf_append_printf(key, sizeof(key), 0, "ip%u", index);
            }
            ip.str_to(ip_buf);
            root[key] = ip_buf;
            index++;
          }
        }
        root[ESPHOME_F("name")] = App.get_name();
        if (!App.get_friendly_name().empty()) {
          root[ESPHOME_F("friendly_name")] = App.get_friendly_name();
        }
#ifdef USE_API
        root[ESPHOME_F("port")] = api::global_api_server->get_port();
#endif
        root[ESPHOME_F("version")] = ESPHOME_VERSION;
        char mac_buf[MAC_ADDRESS_BUFFER_SIZE];
        get_mac_address_into_buffer(mac_buf);
        root[ESPHOME_F("mac")] = mac_buf;

#ifdef USE_ESP8266
        root[ESPHOME_F("platform")] = ESPHOME_F("ESP8266");
#endif
#ifdef USE_ESP32
        root[ESPHOME_F("platform")] = ESPHOME_F("ESP32");
#endif
#ifdef USE_LIBRETINY
        root[ESPHOME_F("platform")] = lt_cpu_get_model_name();
#endif

        root[ESPHOME_F("board")] = ESPHOME_BOARD;
#if defined(USE_WIFI)
        root[ESPHOME_F("network")] = ESPHOME_F("wifi");
#elif defined(USE_ETHERNET)
        root[ESPHOME_F("network")] = ESPHOME_F("ethernet");
#endif

#ifdef ESPHOME_PROJECT_NAME
        root[ESPHOME_F("project_name")] = ESPHOME_PROJECT_NAME;
        root[ESPHOME_F("project_version")] = ESPHOME_PROJECT_VERSION;
#endif  // ESPHOME_PROJECT_NAME

#ifdef USE_DASHBOARD_IMPORT
        root[ESPHOME_F("package_import_url")] = dashboard_import::get_package_import_url();
#endif

#ifdef USE_API_NOISE
        root[api::global_api_server->get_noise_ctx().has_psk() ? ESPHOME_F("api_encryption")
                                                               : ESPHOME_F("api_encryption_supported")] =
            ESPHOME_F("Noise_NNpsk0_25519_ChaChaPoly_SHA256");
#endif
      },
      2, this->discovery_info_.retain);
  // NOLINTEND(clang-analyzer-cplusplus.NewDeleteLeaks)
}

#ifdef USE_LOGGER
void MQTTClientComponent::on_log(uint8_t level, const char *tag, const char *message, size_t message_len) {
  (void) tag;
  if (level <= this->log_level_ && this->is_connected()) {
    this->publish(this->log_message_.topic.c_str(), message, message_len, this->log_message_.qos,
                  this->log_message_.retain);
  }
}
#endif

void MQTTClientComponent::dump_config() {
  char ip_buf[network::IP_ADDRESS_BUFFER_SIZE];
  // clang-format off
  ESP_LOGCONFIG(TAG,
                "MQTT:\n"
                "  Server Address: %s:%u (%s)\n"
                "  Username: " LOG_SECRET("'%s'") "\n"
                "  Client ID: " LOG_SECRET("'%s'") "\n"
                "  Clean Session: %s",
                this->credentials_.address.c_str(), this->credentials_.port, this->ip_.str_to(ip_buf),
                this->credentials_.username.c_str(), this->credentials_.client_id.c_str(),
                YESNO(this->credentials_.clean_session));
  // clang-format on
#ifdef USE_ESP32
  if (const MQTTTransport transport = this->mqtt_backend_.get_transport();
      transport != MQTTTransport::MQTT_TRANSPORT_TCP) {
    ESP_LOGCONFIG(TAG,
                  "  Transport: %s\n"
                  "  WebSocket Path: '%s'",
                  transport == MQTTTransport::MQTT_TRANSPORT_WSS ? LOG_STR_LITERAL("wss") : LOG_STR_LITERAL("ws"),
                  this->mqtt_backend_.get_ws_path());
  }
#endif
#if defined(USE_MQTT_CERT_BUNDLE)
  ESP_LOGCONFIG(TAG, "  TLS: certificate bundle");
#elif defined(USE_MQTT_TLS_INSECURE)
  ESP_LOGCONFIG(TAG, "  TLS: no verification");
#elif defined(USE_MQTT_TLS)
  ESP_LOGCONFIG(TAG, "  TLS: CA certificate");
#endif
  if (this->is_discovery_ip_enabled()) {
    ESP_LOGCONFIG(TAG, "  Discovery IP enabled");
  }
  if (!this->discovery_info_.prefix.empty()) {
    ESP_LOGCONFIG(TAG,
                  "  Discovery prefix: '%s'\n"
                  "  Discovery retain: %s",
                  this->discovery_info_.prefix.c_str(), YESNO(this->discovery_info_.retain));
  }
  ESP_LOGCONFIG(TAG,
                "  Topic Prefix: '%s'\n"
                "  Max Payload Size: %d",
                this->topic_prefix_.c_str(), MQTT_MAX_PAYLOAD_SIZE);
  if (!this->log_message_.topic.empty()) {
    ESP_LOGCONFIG(TAG, "  Log Topic: '%s'", this->log_message_.topic.c_str());
  }
  if (!this->availability_.topic.empty()) {
    ESP_LOGCONFIG(TAG, "  Availability: '%s'", this->availability_.topic.c_str());
  }
}
bool MQTTClientComponent::can_proceed() {
  return network::is_disabled() || this->state_ == MQTT_CLIENT_DISABLED || this->is_connected() ||
         !this->wait_for_connection_;
}

void MQTTClientComponent::start_dnslookup_() {
  this->status_set_warning();
  // No lookup can start before the network is up: there is no DNS server to ask yet.
  // Stay disconnected, and loop() calls this again as soon as it is up.
  this->waiting_for_network_ = !network::is_connected();
  if (this->waiting_for_network_)
    return;

  for (auto &subscription : this->subscriptions_) {
    subscription.subscribed = false;
    subscription.resubscribe_timeout = 0;
  }

  this->dns_resolve_error_ = false;
  this->dns_resolved_ = false;
  ip_addr_t addr;
  err_t err;
  {
    LwIPLock lock;
#if USE_NETWORK_IPV6
    err = dns_gethostbyname_addrtype(this->credentials_.address.c_str(), &addr, MQTTClientComponent::dns_found_callback,
                                     this, LWIP_DNS_ADDRTYPE_IPV6_IPV4);
#else
    err = dns_gethostbyname_addrtype(this->credentials_.address.c_str(), &addr, MQTTClientComponent::dns_found_callback,
                                     this, LWIP_DNS_ADDRTYPE_IPV4);
#endif /* USE_NETWORK_IPV6 */
  }
  switch (err) {
    case ERR_OK: {
      // Got IP immediately
      this->dns_resolved_ = true;
      this->ip_ = network::IPAddress(&addr);
      this->start_connect_();
      return;
    }
    case ERR_INPROGRESS: {
      // wait for callback
      ESP_LOGD(TAG, "Resolving broker IP address");
      break;
    }
    default:
    case ERR_ARG: {
      // The lookup never started, so there is no answer to wait for; loop() tries again in 5 seconds
      ESP_LOGW(TAG, "Error resolving broker IP address: %d", err);
      this->state_ = MQTT_CLIENT_DISCONNECTED;
      this->disconnect_reason_ = static_cast<int8_t>(MQTTClientDisconnectReason::DNS_RESOLVE_ERROR);
      this->connect_begin_ = millis();
      return;
    }
  }

  this->state_ = MQTT_CLIENT_RESOLVING_ADDRESS;
  this->connect_begin_ = millis();
}
void MQTTClientComponent::check_dnslookup_() {
  if (!this->dns_resolved_ && millis() - this->connect_begin_ > 20000) {
    this->dns_resolve_error_ = true;
  }

  if (this->dns_resolve_error_) {
    ESP_LOGW(TAG, "Couldn't resolve IP address for '%s'", this->credentials_.address.c_str());
    this->state_ = MQTT_CLIENT_DISCONNECTED;
    this->disconnect_reason_ = static_cast<int8_t>(MQTTClientDisconnectReason::DNS_RESOLVE_ERROR);
    return;
  }

  if (!this->dns_resolved_) {
    return;
  }

  char ip_buf[network::IP_ADDRESS_BUFFER_SIZE];
  ESP_LOGD(TAG, "Resolved broker IP address to %s", this->ip_.str_to(ip_buf));
  this->start_connect_();
}
#if defined(USE_ESP8266) && LWIP_VERSION_MAJOR == 1
void MQTTClientComponent::dns_found_callback(const char *name, ip_addr_t *ipaddr, void *callback_arg) {
#else
void MQTTClientComponent::dns_found_callback(const char *name, const ip_addr_t *ipaddr, void *callback_arg) {
#endif
  auto *a_this = (MQTTClientComponent *) callback_arg;
  if (ipaddr == nullptr) {
    a_this->dns_resolve_error_ = true;
  } else {
    a_this->ip_ = network::IPAddress(ipaddr);
    a_this->dns_resolved_ = true;
  }
}

void MQTTClientComponent::start_connect_() {
  if (!network::is_connected())
    return;

  ESP_LOGI(TAG, "Connecting");
  // Force disconnect first
  this->mqtt_backend_.disconnect();

  this->mqtt_backend_.set_client_id(this->credentials_.client_id.c_str());
  this->mqtt_backend_.set_clean_session(this->credentials_.clean_session);
  const char *username = nullptr;
  if (!this->credentials_.username.empty())
    username = this->credentials_.username.c_str();
  const char *password = nullptr;
  if (!this->credentials_.password.empty())
    password = this->credentials_.password.c_str();

  this->mqtt_backend_.set_credentials(username, password);

  this->mqtt_backend_.set_server(this->credentials_.address.c_str(), this->credentials_.port);
  if (!this->last_will_.topic.empty()) {
    this->mqtt_backend_.set_will(this->last_will_.topic.c_str(), this->last_will_.qos, this->last_will_.retain,
                                 this->last_will_.payload.c_str());
  }

  this->session_present_ = false;
  this->mqtt_backend_.connect();
  this->state_ = MQTT_CLIENT_CONNECTING;
  this->connect_begin_ = millis();
}
bool MQTTClientComponent::is_connected() {
  return this->state_ == MQTT_CLIENT_CONNECTED && this->mqtt_backend_.connected();
}

void MQTTClientComponent::check_connected() {
  if (!this->mqtt_backend_.connected()) {
    if (millis() - this->connect_begin_ > 60000) {
      this->state_ = MQTT_CLIENT_DISCONNECTED;
      this->start_dnslookup_();
    }
    return;
  }

  this->state_ = MQTT_CLIENT_CONNECTED;
  this->sent_birth_message_ = false;
#ifdef USE_MQTT_CRASH_LOG
  this->crash_log_retry_ = false;
#endif
  this->status_clear_warning();
  ESP_LOGI(TAG, "Connected");
  // MQTT Client needs some time to be fully set up.
  delay(100);  // NOLINT

#if defined(USE_MQTT_SESSION_PERSISTENCE) || defined(MQTT_CLIENT_QUEUES_MESSAGES)
  this->subscribes_sent_ = 0;
#endif
#ifdef USE_MQTT_SESSION_PERSISTENCE
  const bool resumed =
      session_has_subscriptions(this->session_present_, this->session_fingerprint_, this->subscriptions_fingerprint_());
  this->subacks_settled_ = resumed;
  if (resumed) {
    for (auto &subscription : this->subscriptions_)
      subscription.subscribed = true;
  } else {
    // Untrusted until all are acknowledged again, so a reset part way through does not trust a partial session;
    // topics only an older firmware used stay subscribed in the session
    this->set_session_fingerprint_(UNTRUSTED_SESSION_FINGERPRINT);
  }
#endif
  this->resubscribe_subscriptions_();
#ifdef USE_MQTT_CRASH_LOG
#ifdef USE_MQTT_SESSION_PERSISTENCE
  // Otherwise sent once the SUBACKs are in, so its own SUBACK is never counted
  if (resumed) {
    this->subscribe_crash_log_();
  }
#else
  this->subscribe_crash_log_();
#endif
#endif
  this->send_device_info_();

  for (MQTTComponent *component : this->children_)
    component->schedule_resend_state();
  // The delay above yields, so the link may already be gone
  if (this->is_connected())
    this->on_connect_.call(this->session_present_);
}

void MQTTClientComponent::loop() {
  // Call the backend loop first
  mqtt_backend_.loop();
#ifdef MQTT_CLIENT_QUEUES_MESSAGES
  if (this->pending_.has_work())
    this->dispatch_pending_messages_();
#endif

  if (this->disconnect_reason_ != NO_DISCONNECT) {
    int8_t raw;
    {
#ifdef MQTT_CLIENT_QUEUES_MESSAGES
      // Read and clear in one step; the backend may report another disconnect from its network task
      LockGuard guard{this->network_lock_};
#endif
      raw = this->disconnect_reason_;
      this->disconnect_reason_ = NO_DISCONNECT;
    }
    const auto reason = static_cast<MQTTClientDisconnectReason>(raw);
    const LogString *reason_s = MQTTDisconnectReasonStrings::get_log_str(reason);
    if (!network::is_connected()) {
      reason_s = LOG_STR("WiFi disconnected");
    }
    ESP_LOGW(TAG, "Disconnected: %s", LOG_STR_ARG(reason_s));
    this->on_disconnect_.call(reason);
  }

  const uint32_t now = App.get_loop_component_start_time();

  switch (this->state_) {
    case MQTT_CLIENT_DISABLED:
      return;  // Return to avoid a reboot when disabled
    case MQTT_CLIENT_DISCONNECTED:
      // Back off 5 s after a failed attempt. Without a network no attempt was made, so the
      // first one starts as soon as the network is up instead of 5 s after boot.
      if (this->waiting_for_network_ || now - this->connect_begin_ > 5000) {
        this->start_dnslookup_();
      }
      break;
    case MQTT_CLIENT_RESOLVING_ADDRESS:
      this->check_dnslookup_();
      break;
    case MQTT_CLIENT_CONNECTING:
      this->check_connected();
      break;
    case MQTT_CLIENT_CONNECTED:
      if (!this->mqtt_backend_.connected()) {
        this->state_ = MQTT_CLIENT_DISCONNECTED;
        ESP_LOGW(TAG, "Lost client connection");
        this->start_dnslookup_();
      } else {
        this->last_connected_ = now;
        const bool all_subscribed = this->resubscribe_subscriptions_();
#ifdef USE_MQTT_CRASH_LOG
        if (this->crash_log_retry_ && this->mqtt_backend_.can_subscribe())
          this->subscribe_crash_log_();
#endif
#ifdef USE_MQTT_SESSION_PERSISTENCE
        if (all_subscribed && !this->subacks_settled_)
          this->check_subacks_();
#endif
        // Online only once every paced SUBSCRIBE is out, so no command for an unsubscribed topic is lost
        if (all_subscribed && !this->birth_message_.topic.empty() && !this->sent_birth_message_) {
          this->sent_birth_message_ = this->publish(this->birth_message_);
        }

        // Process pending resends for all MQTT components centrally
        // Limit work per loop iteration to avoid triggering task WDT on reconnect
        {
          uint8_t resend_count = 0;
          for (MQTTComponent *component : this->children_) {
            if (component->is_resend_pending()) {
              // A busy link ends the pass, so payloads are not rebuilt only to be dropped
              if (!this->mqtt_backend_.can_publish())
                break;
              component->process_resend();
              if (++resend_count >= MAX_RESENDS_PER_LOOP)
                break;
            }
          }
        }
      }
      break;
  }

  if (millis() - this->last_connected_ > this->reboot_timeout_ && this->reboot_timeout_ != 0) {
    ESP_LOGE(TAG, "Can't connect; restarting");
    App.reboot();
  }
}
float MQTTClientComponent::get_setup_priority() const { return setup_priority::AFTER_WIFI; }

// Subscribe
bool MQTTClientComponent::subscribe_(const char *topic, uint8_t qos) {
  if (!this->is_connected())
    return false;

  bool ret = this->mqtt_backend_.subscribe(topic, qos);
  yield();

  if (ret) {
    ESP_LOGV(TAG, "subscribe(topic='%s')", topic);
    return true;
  }
  // A busy skip (send buffer full or client lock held) is not a failure; the caller retries later
  if (!this->mqtt_backend_.can_publish())
    return false;
  delay(5);
  ESP_LOGV(TAG, "Subscribe failed for topic='%s'. Will retry", topic);
  this->status_momentary_warning(1000);
  return false;
}
// Out of line so the topic buffer is not part of loop()'s stack frame
__attribute__((noinline)) bool MQTTClientComponent::subscribe_topic_(const MQTTTopicSource &topic, uint8_t qos) {
  char buf[MQTT_DEFAULT_TOPIC_MAX_LEN];
  return this->subscribe_(topic.build(buf).c_str(), qos);
}

bool MQTTClientComponent::can_subscribe_() const {
#ifdef MQTT_CLIENT_QUEUES_MESSAGES
  // As the ESP32 backend does: room for each unanswered SUBSCRIBE's retained message in the waiting queue.
  // The SUBACKs are read before the queue size, so retained data queued after a counted SUBACK is seen
  const uint16_t answered = this->subacks_.received();
  return subscribe_fits(this->subscribes_sent_, answered, MQTTMessageQueue::MAX_MESSAGES - this->pending_.size());
#else
  return this->mqtt_backend_.can_subscribe();
#endif
}

void MQTTClientComponent::resubscribe_subscription_(MQTTSubscription *sub) {
  if (sub->subscribed)
    return;

  const uint32_t now = millis();
  bool do_resub = sub->resubscribe_timeout == 0 || now - sub->resubscribe_timeout > 1000;

  // Paced so the connect burst fits the backend queue
  if (do_resub && this->can_subscribe_()) {
    sub->subscribed = this->subscribe_topic_(sub->topic, sub->qos);
    sub->resubscribe_timeout = now;
#if defined(USE_MQTT_SESSION_PERSISTENCE) || defined(MQTT_CLIENT_QUEUES_MESSAGES)
    // Counted for the session fingerprint tally and for subscribe pacing
    if (sub->subscribed)
      this->subscribes_sent_++;
#endif
  }
}
bool MQTTClientComponent::resubscribe_subscriptions_() {
  bool all_subscribed = true;
  for (auto &subscription : this->subscriptions_) {
    this->resubscribe_subscription_(&subscription);
    all_subscribed &= subscription.subscribed;
  }
  return all_subscribed;
}

#ifdef USE_MQTT_SESSION_PERSISTENCE
// Out of line so the topic buffer is not part of loop()'s stack frame
__attribute__((noinline)) uint32_t MQTTClientComponent::subscriptions_fingerprint_() {
  // Seeded with the config hash, so a new firmware config sends every subscription once
  uint32_t fingerprint = App.get_config_hash();
  char buf[MQTT_DEFAULT_TOPIC_MAX_LEN];
  for (const auto &subscription : this->subscriptions_)
    fingerprint = add_subscription_fingerprint(fingerprint, subscription.topic.build(buf).c_str(), subscription.qos);
  return fingerprint;
}

void MQTTClientComponent::check_subacks_() {
#ifdef USE_ESP32
  const SubackTally tally = this->mqtt_backend_.get_subacks().tally(this->subscribes_sent_);
#else
  const SubackTally tally = this->subacks_.tally(this->subscribes_sent_);
#endif
  if (tally == SubackTally::SUBACK_TALLY_PENDING)
    return;
  this->subacks_settled_ = true;
  // Trusted only once the broker granted every SUBSCRIBE, so a reset or a lost link before that sends them again,
  // and a refused one is tried again at the next connect
  if (tally == SubackTally::SUBACK_TALLY_ALL_GRANTED)
    this->set_session_fingerprint_(this->subscriptions_fingerprint_());
#ifdef USE_MQTT_CRASH_LOG
  this->subscribe_crash_log_();
#endif
}

void MQTTClientComponent::set_session_fingerprint_(uint32_t fingerprint) {
  if (this->session_fingerprint_ == fingerprint)
    return;
  this->session_fingerprint_ = fingerprint;
  store_session_fingerprint(&this->session_fingerprint_);
}
#endif

#ifdef USE_MQTT_CRASH_LOG
void MQTTClientComponent::subscribe_crash_log_() {
  // Best effort: a refused subscription is tried again at the next connection
  if (!this->crash_log_offered_)
    return;
  char topic[ESPHOME_TOPIC_BUFFER_SIZE];
  format_esphome_topic(topic, "logs");
  const bool sent = this->subscribe_(topic, 0);
  // A busy skip is tried again from loop() on this connection
  this->crash_log_retry_ = !sent && !this->mqtt_backend_.can_publish();
#ifdef MQTT_CLIENT_QUEUES_MESSAGES
  if (sent) {
    // Counted for pacing, since its SUBACK is; with session persistence it is sent after the tally settles
    this->subscribes_sent_++;
  }
#endif
}

void MQTTClientComponent::handle_crash_log_request_(StringRef topic, StringRef payload) {
  // Only the CLI's empty request counts: a log_topic pointing at this topic would otherwise replay the crash
  // log for every line it logs
  if (!this->crash_log_offered_ || !payload.empty())
    return;
  char logs_topic[ESPHOME_TOPIC_BUFFER_SIZE];
  format_esphome_topic(logs_topic, "logs");
  if (topic == logs_topic)
    logger::log_crash_to_client();
}
#endif

static StringRef static_topic_builder(const void *context, std::span<char, MQTT_DEFAULT_TOPIC_MAX_LEN>) {
  return StringRef(static_cast<const char *>(context));
}
// Same as static_topic_builder, but a distinct function so its address marks the topics to free
static StringRef copied_topic_builder(const void *context, std::span<char, MQTT_DEFAULT_TOPIC_MAX_LEN>) {
  return StringRef(static_cast<const char *>(context));
}

MQTTTopicSource static_topic(const char *topic) { return {static_topic_builder, topic}; }

// The sub-device segment only grows the buffer, so the Python size stays a safe lower bound
static_assert(MQTT_DEFAULT_TOPIC_MAX_LEN - MQTT_SUB_DEVICE_SEGMENT_MAX_LEN == 248,
              "update MQTT_DEFAULT_TOPIC_MAX_LEN in mqtt/__init__.py");

#ifdef USE_ESP8266
// mqtt/__init__.py picks this source only for topics that fit
static StringRef progmem_topic_builder(const void *context, std::span<char, MQTT_DEFAULT_TOPIC_MAX_LEN> buf) {
  size_t len = buf_append_str_p(buf.data(), buf.size(), 0, static_cast<const char *>(context));
  return StringRef(buf.data(), len);
}

MQTTTopicSource progmem_topic(ProgmemStr topic) {
  return {progmem_topic_builder, reinterpret_cast<const char *>(topic)};
}
#endif

MQTTTopicSource MQTTClientComponent::copy_topic(StringRef topic) {
  char *copy = new char[topic.size() + 1];  // NOLINT(cppcoreguidelines-owning-memory)
  memcpy(copy, topic.c_str(), topic.size());
  copy[topic.size()] = '\0';
  return {copied_topic_builder, copy};
}

void MQTTClientComponent::add_subscription_(MQTTTopicSource topic, mqtt_subscription_callback_t callback, bool boxed,
                                            uint8_t qos) {
  auto &subscription = this->subscriptions_.emplace_back(MQTTSubscription{
      .topic = topic,
      .callback = callback,
      .resubscribe_timeout = 0,
      .qos = qos,
      .subscribed = false,
      .boxed = boxed,
      .removed = false,
  });
  this->resubscribe_subscription_(&subscription);
}

// Out of line so the topic buffer is not part of unsubscribe()'s stack frame
__attribute__((noinline)) static bool topic_equals(const MQTTTopicSource &source, const std::string &topic) {
  char buf[MQTT_DEFAULT_TOPIC_MAX_LEN];
  return source.build(buf) == topic;
}

void MQTTClientComponent::unsubscribe(const std::string &topic) {
#ifdef USE_MQTT_SESSION_PERSISTENCE
  // Before the broker drops the topic, so a reset in between cannot leave a matching fingerprint
  this->set_session_fingerprint_(UNTRUSTED_SESSION_FINGERPRINT);
#endif
  bool ret = this->mqtt_backend_.unsubscribe(topic.c_str());
  yield();
  if (ret) {
    ESP_LOGV(TAG, "unsubscribe(topic='%s')", topic.c_str());
  } else {
    delay(5);
    ESP_LOGV(TAG, "Unsubscribe failed for topic='%s'.", topic.c_str());
    this->status_momentary_warning(1000);
  }

  for (auto &subscription : this->subscriptions_) {
    if (topic_equals(subscription.topic, topic))
      subscription.removed = true;
  }
  // A callback may be running; the outermost dispatch erases them once it returns.
  if (this->dispatching_) {
    this->removed_while_dispatching_ = true;
  } else {
    this->erase_removed_subscriptions_();
  }
}

void MQTTClientComponent::erase_removed_subscriptions_() {
  auto it = this->subscriptions_.begin();
  while (it != this->subscriptions_.end()) {
    if (it->removed) {
      if (it->boxed)
        it->callback.free_boxed();
      if (it->topic.builder == copied_topic_builder)
        delete[] static_cast<const char *>(it->topic.context);  // NOLINT(cppcoreguidelines-owning-memory)
      it = this->subscriptions_.erase(it);
    } else {
      ++it;
    }
  }
}

// Publish
bool MQTTClientComponent::publish(const std::string &topic, const std::string &payload, uint8_t qos, bool retain) {
  return this->publish(topic, payload.data(), payload.size(), qos, retain);
}

bool MQTTClientComponent::publish(const std::string &topic, const char *payload, size_t payload_length, uint8_t qos,
                                  bool retain) {
  return this->publish(topic.c_str(), payload, payload_length, qos, retain);
}

bool MQTTClientComponent::publish(const MQTTMessage &message) {
  return this->publish(message.topic.c_str(), message.payload.c_str(), message.payload.length(), message.qos,
                       message.retain);
}
bool MQTTClientComponent::publish(const char *topic, const char *payload, size_t payload_length, uint8_t qos,
                                  bool retain) {
  return this->publish_result(topic, payload, payload_length, qos, retain) ==
         MQTTPublishResult::MQTT_PUBLISH_RESULT_SENT;
}
MQTTPublishResult MQTTClientComponent::publish_result(const char *topic, const char *payload, size_t payload_length,
                                                      uint8_t qos, bool retain) {
  if (!this->is_connected()) {
    return MQTTPublishResult::MQTT_PUBLISH_RESULT_FAILED;
  }
  size_t topic_len = strlen(topic);
  bool logging_topic = (topic_len == this->log_message_.topic.size()) &&
                       (memcmp(this->log_message_.topic.c_str(), topic, topic_len) == 0);
  // A busy link is reported before the retry and warning below
  MQTTPublishResult result = this->mqtt_backend_.publish_result(topic, payload, payload_length, qos, retain);
  delay(0);
  if (result == MQTTPublishResult::MQTT_PUBLISH_RESULT_FAILED && !logging_topic && this->is_connected()) {
    delay(0);
    result = this->mqtt_backend_.publish_result(topic, payload, payload_length, qos, retain);
    delay(0);
  }
  if (result == MQTTPublishResult::MQTT_PUBLISH_RESULT_BUSY)
    return result;
  const bool ret = result == MQTTPublishResult::MQTT_PUBLISH_RESULT_SENT;

  if (!logging_topic) {
    if (ret) {
      ESP_LOGV(TAG, "Publish(topic='%s' retain=%d qos=%d)", topic, retain, qos);
      ESP_LOGVV(TAG, "Publish payload (len=%u): '%.*s'", payload_length, static_cast<int>(payload_length), payload);
    } else {
      ESP_LOGV(TAG, "Publish failed for topic='%s' (len=%u). Will retry", topic, payload_length);
      this->status_momentary_warning(1000);
    }
  }
  return result;
}

bool MQTTClientComponent::publish_json(const char *topic, json::JsonBuildRef f, uint8_t qos, bool retain) {
  auto message = json::build_json(f);
  return this->publish(topic, message.c_str(), message.size(), qos, retain);
}

void MQTTClientComponent::enable() {
  if (this->state_ != MQTT_CLIENT_DISABLED)
    return;
  ESP_LOGD(TAG, "Enabling");
  this->state_ = MQTT_CLIENT_DISCONNECTED;
  this->last_connected_ = millis();
  this->start_dnslookup_();
}

void MQTTClientComponent::disable() {
  if (this->state_ == MQTT_CLIENT_DISABLED)
    return;
  ESP_LOGD(TAG, "Disabling");
  this->state_ = MQTT_CLIENT_DISABLED;
  this->mqtt_backend_.disconnect();
}

// Out of line so the topic buffer is off the stack while the matched callback runs
__attribute__((noinline)) static bool topic_matches(const char *message, const MQTTTopicSource &topic) {
  char buf[MQTT_DEFAULT_TOPIC_MAX_LEN];
  return topic_match(message, topic.build(buf).c_str());
}

inline void ESPHOME_ALWAYS_INLINE MQTTClientComponent::dispatch_message_(StringRef topic, StringRef payload) {
#ifdef USE_MQTT_CRASH_LOG
  this->handle_crash_log_request_(topic, payload);
#endif
  // Indexed with the count taken up front: a callback may subscribe, which can reallocate the
  // vector, and the new entry waits for the next message.
  // Only the outermost dispatch erases what was unsubscribed meanwhile.
  const bool outermost = !this->dispatching_;
  {
    DispatchGuard dispatching(this->dispatching_);
    const size_t count = this->subscriptions_.size();
    for (size_t i = 0; i < count; i++) {
      const auto &subscription = this->subscriptions_[i];
      if (!subscription.removed && topic_matches(topic.c_str(), subscription.topic))
        subscription.callback.call(topic, payload);
    }
  }
  if (outermost && this->removed_while_dispatching_) {
    this->removed_while_dispatching_ = false;
    this->erase_removed_subscriptions_();
  }
}

void MQTTClientComponent::on_message(StringRef topic, StringRef payload) {
#ifdef MQTT_CLIENT_QUEUES_MESSAGES
  // The lengths are stored in 16 bits; the receive callback already rejects longer payloads
  if (topic.size() > UINT16_MAX || payload.size() > MQTT_MAX_PAYLOAD_SIZE) {
    this->count_drop_();
    return;
  }
  MQTTPendingMessage *message = this->new_pending_message_(topic, payload.size());
  if (message == nullptr)
    return;
  memcpy(message->payload(), payload.c_str(), payload.size());
  this->queue_message_(message);
#else
  this->dispatch_message_(topic, payload);
#endif
}

#ifdef MQTT_CLIENT_QUEUES_MESSAGES
static_assert(MQTT_MAX_PAYLOAD_SIZE <= UINT16_MAX, "MQTTPendingMessage stores the payload length in 16 bits");
MQTTPendingMessage *MQTTClientComponent::new_pending_message_(StringRef topic, size_t payload_len) {
  bool reserved;
  {
    // Reserved under the lock, so a partial receive and a main-loop on_message() cannot both take the last slot
    LockGuard guard{this->network_lock_};
    reserved = this->pending_.reserve();
  }
  MQTTPendingMessage *message = reserved ? MQTTPendingMessage::create(topic, payload_len) : nullptr;
  if (message == nullptr) {
    if (reserved)
      this->release_slot_();
    this->count_drop_();
  }
  return message;
}

void MQTTClientComponent::release_slot_() {
  LockGuard guard{this->network_lock_};
  this->pending_.release(1);
}

void MQTTClientComponent::abandon_receiving_() {
  if (this->receiving_ == nullptr)
    return;
  MQTTPendingMessage::destroy(this->receiving_);
  this->receiving_ = nullptr;
  this->release_slot_();
}

void MQTTClientComponent::count_drop_() {
  // Counted, not logged: this runs in the network context; loop() reports the count
  {
    LockGuard guard{this->network_lock_};
    this->pending_.count_drop();
  }
  App.wake_loop_threadsafe();
}

void MQTTClientComponent::queue_message_(MQTTPendingMessage *message) {
  // LibreTiny: this runs in the async_tcp task, and a command such as restart would block that task while its
  // teardown waits for the MQTT and API traffic only that task can send, so commands run on the main loop.
  // IMPORTANT: Queuing for the main loop is REQUIRED to prevent stack overflow crashes on ESP8266.
  //
  // On ESP8266, this callback is invoked directly from the lwIP/AsyncTCP network stack
  // which runs in the "sys" context with a very limited stack (~4KB). By the time we
  // reach this function, the stack is already partially consumed by the network
  // processing chain: tcp_input -> AsyncClient::_recv -> AsyncMqttClient::_onMessage -> here.
  //
  // MQTT subscription callbacks can trigger arbitrary user actions (automations, HTTP
  // requests, sensor updates, etc.) which may have deep call stacks of their own.
  // For example, an HTTP request action requires: DNS lookup -> TCP connect -> TLS
  // handshake (if HTTPS) -> request formatting. This easily overflows the remaining
  // system stack space, causing a LoadStoreAlignmentCause exception or silent corruption.
  //
  // By dispatching from loop(), we ensure callbacks execute with a fresh, full-size
  // stack in the normal application context rather than the constrained network task.
  //
  // DO NOT DISPATCH HERE DIRECTLY without understanding the above. It may appear to work
  // in simple tests but will cause crashes with complex automations.
  bool was_empty;
  {
    LockGuard guard{this->network_lock_};  // the network context appends, the main loop takes the list
    was_empty = this->pending_.push(message);
  }
  if (was_empty)
    App.wake_loop_threadsafe();  // once per batch: the main loop may be asleep
}

void MQTTClientComponent::dispatch_pending_messages_() {
  MQTTPendingMessage *message;
  uint16_t dropped;
  {
    LockGuard guard{this->network_lock_};
    message = this->pending_.take();
    dropped = this->pending_.take_drops();
  }
  if (dropped != 0) {
    ESP_LOGW(TAG, "Dropped %u messages: too many waiting, too long or out of memory", dropped);
  }
  while (message != nullptr) {
    MQTTPendingMessage *next = message->next;
    this->dispatch_message_(StringRef(message->topic(), message->topic_len),
                            StringRef(message->payload(), message->payload_len));
    MQTTPendingMessage::destroy(message);
    this->release_slot_();  // each slot frees as soon as its message does
    message = next;
    App.feed_wdt();  // callbacks run back to back here, so a long burst must not trip the watchdog
  }
}
#endif

// Setters
void MQTTClientComponent::disable_log_message() { this->log_message_.topic = ""; }
bool MQTTClientComponent::is_log_message_enabled() const { return !this->log_message_.topic.empty(); }
void MQTTClientComponent::register_mqtt_component(MQTTComponent *component) { this->children_.push_back(component); }
void MQTTClientComponent::set_keep_alive(uint16_t keep_alive_s) { this->mqtt_backend_.set_keep_alive(keep_alive_s); }
const MQTTDiscoveryInfo &MQTTClientComponent::get_discovery_info() const { return this->discovery_info_; }
const std::string &MQTTClientComponent::get_topic_prefix() const { return this->topic_prefix_; }
void MQTTClientComponent::disable_birth_message() {
  this->birth_message_.topic = "";
  this->recalculate_availability_();
}
void MQTTClientComponent::disable_shutdown_message() {
  this->shutdown_message_.topic = "";
  this->recalculate_availability_();
}
bool MQTTClientComponent::is_discovery_enabled() const { return !this->discovery_info_.prefix.empty(); }
bool MQTTClientComponent::is_discovery_ip_enabled() const { return this->discovery_info_.discover_ip; }
const Availability &MQTTClientComponent::get_availability() { return this->availability_; }
void MQTTClientComponent::recalculate_availability_() {
  if (this->birth_message_.topic.empty() || this->birth_message_.topic != this->last_will_.topic) {
    this->availability_.topic = "";
    return;
  }
  this->availability_.topic = this->birth_message_.topic;
  this->availability_.payload_available = this->birth_message_.payload;
  this->availability_.payload_not_available = this->last_will_.payload;
}

void MQTTClientComponent::set_last_will(MQTTMessage &&message) {
  this->last_will_ = std::move(message);
  this->recalculate_availability_();
}

void MQTTClientComponent::set_birth_message(MQTTMessage &&message) {
  this->birth_message_ = std::move(message);
  this->recalculate_availability_();
}

void MQTTClientComponent::set_discovery_info(std::string &&prefix, MQTTDiscoveryUniqueIdGenerator unique_id_generator,
                                             MQTTDiscoveryObjectIdGenerator object_id_generator, bool retain,
                                             bool discover_ip, bool clean) {
  this->discovery_info_.prefix = std::move(prefix);
  this->discovery_info_.discover_ip = discover_ip;
  this->discovery_info_.unique_id_generator = unique_id_generator;
  this->discovery_info_.object_id_generator = object_id_generator;
  this->discovery_info_.retain = retain;
  this->discovery_info_.clean = clean;
}

void MQTTClientComponent::disable_last_will() { this->last_will_.topic = ""; }

void MQTTClientComponent::disable_discovery() {
  this->discovery_info_ = MQTTDiscoveryInfo{
      .prefix = "",
      .retain = false,
      .discover_ip = false,
      .clean = false,
      .unique_id_generator = MQTT_LEGACY_UNIQUE_ID_GENERATOR,
      .object_id_generator = MQTT_NONE_OBJECT_ID_GENERATOR,
  };
}
void MQTTClientComponent::on_shutdown() {
  // teardown() disconnects once the broker has confirmed the shutdown message
  this->shutdown_message_sent_ = !this->shutdown_message_.topic.empty() && this->is_connected() &&
                                 this->mqtt_backend_.publish_tracked(this->shutdown_message_);
}

bool MQTTClientComponent::teardown() {
#ifdef USE_ESP8266
  // Core no longer runs loop() here, and it is what sends buffered TLS output
  this->mqtt_backend_.loop();
  // Not queued yet: retry, and if it never is, the teardown timeout cuts the link without DISCONNECT so the
  // broker publishes the Last Will instead
  if (!this->shutdown_message_sent_ && !this->shutdown_message_.topic.empty() && this->is_connected()) {
    this->on_shutdown();
    return false;
  }
#endif
  // A disconnect drops a message the broker has not confirmed; the core's teardown timeout bounds the wait
  if (this->shutdown_message_sent_ && this->mqtt_backend_.connected() && !this->mqtt_backend_.publish_acknowledged())
    return false;
  this->mqtt_backend_.disconnect();
  // Wait for the broker to close after DISCONNECT, so a reboot does not cut it off
  return !this->mqtt_backend_.link_open();
}

#ifdef USE_ESP8266
void MQTTClientComponent::on_powerdown() {
  // Teardown ran out of time before DISCONNECT: the restart would leave the socket open, and the broker sends no
  // Last Will when the next boot takes the session over. Once DISCONNECT is sent, connected() is false and the link
  // is left alone: a reset could make the broker drop a DISCONNECT it has not read yet and publish the Last Will.
  if (this->mqtt_backend_.connected()) {
    this->mqtt_backend_.close_now();
    delay(100);  // NOLINT: once per reboot or deep sleep, lets the reset leave before the restart
  }
}
#endif

MQTTClientComponent *global_mqtt_client = nullptr;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

}  // namespace esphome::mqtt

#endif  // USE_MQTT
