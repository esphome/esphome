#pragma once
#include "esphome/core/defines.h"
#ifdef USE_MQTT
#include <string>
#include <map>
#include "esphome/components/network/ip_address.h"
#include "esphome/core/helpers.h"

namespace esphome::mqtt {

enum class MQTTClientDisconnectReason : int8_t {
  TCP_DISCONNECTED = 0,
  MQTT_UNACCEPTABLE_PROTOCOL_VERSION = 1,
  MQTT_IDENTIFIER_REJECTED = 2,
  MQTT_SERVER_UNAVAILABLE = 3,
  MQTT_MALFORMED_CREDENTIALS = 4,
  MQTT_NOT_AUTHORIZED = 5,
  ESP8266_NOT_ENOUGH_SPACE = 6,
  TLS_BAD_FINGERPRINT = 7,
  DNS_RESOLVE_ERROR = 8
};

/// Transport for the broker connection; only the ESP-IDF backend supports WebSocket.
enum class MQTTTransport : uint8_t {
  MQTT_TRANSPORT_TCP = 0,
  MQTT_TRANSPORT_WS = 1,
  MQTT_TRANSPORT_WSS = 2,
};

/// Result of a publish; a link too busy to send without blocking is told apart so the state can be resent.
enum class MQTTPublishResult : uint8_t {
  MQTT_PUBLISH_RESULT_SENT,
  MQTT_PUBLISH_RESULT_BUSY,
  MQTT_PUBLISH_RESULT_FAILED,
};

/// Sets a flag for the guard's scope and restores its previous value on exit.
class DispatchGuard {
 public:
  explicit DispatchGuard(bool &flag) : flag_(flag), previous_(flag) { flag = true; }
  ~DispatchGuard() { this->flag_ = this->previous_; }
  DispatchGuard(const DispatchGuard &) = delete;
  DispatchGuard &operator=(const DispatchGuard &) = delete;

 protected:
  bool &flag_;
  bool previous_;
};

/// internal struct for MQTT messages.
struct MQTTMessage {
  std::string topic;
  std::string payload;
  uint8_t qos;  ///< QoS. Only for last will testaments.
  bool retain;
};

class MQTTBackend {
 public:
  using on_connect_callback_t = void(bool session_present);
  using on_disconnect_callback_t = void(MQTTClientDisconnectReason reason);
  using on_subscribe_callback_t = void(uint16_t packet_id, uint8_t return_code);
  using on_unsubscribe_callback_t = void(uint16_t packet_id);
  using on_message_callback_t = void(const char *topic, const char *payload, size_t len, size_t index, size_t total);
  using on_publish_user_callback_t = void(uint16_t packet_id);

  virtual void set_keep_alive(uint16_t keep_alive) = 0;
  virtual void set_client_id(const char *client_id) = 0;
  virtual void set_clean_session(bool clean_session) = 0;
  virtual void set_credentials(const char *username, const char *password) = 0;
  virtual void set_will(const char *topic, uint8_t qos, bool retain, const char *payload) = 0;
  virtual void set_server(network::IPAddress ip, uint16_t port) = 0;
  virtual void set_server(const char *host, uint16_t port) = 0;
  virtual void set_on_connect(std::function<on_connect_callback_t> &&callback) = 0;
  virtual void set_on_disconnect(std::function<on_disconnect_callback_t> &&callback) = 0;
  virtual void set_on_subscribe(std::function<on_subscribe_callback_t> &&callback) = 0;
  virtual void set_on_unsubscribe(std::function<on_unsubscribe_callback_t> &&callback) = 0;
  virtual void set_on_message(std::function<on_message_callback_t> &&callback) = 0;
  virtual void set_on_publish(std::function<on_publish_user_callback_t> &&callback) = 0;
  virtual bool connected() const = 0;
  // The transport is still open, which can outlast connected() while a disconnect finishes
  virtual bool link_open() const { return this->connected(); }
  virtual void connect() = 0;
  virtual void disconnect() = 0;
  virtual bool subscribe(const char *topic, uint8_t qos) = 0;
  /// Whether another SUBSCRIBE fits the inbound queue.
  virtual bool can_subscribe() const { return true; }
  /// Whether a publish can go out now without blocking the caller.
  virtual bool can_publish() const { return true; }
  virtual bool unsubscribe(const char *topic) = 0;
  virtual bool publish(const char *topic, const char *payload, size_t length, uint8_t qos, bool retain) = 0;
  /// publish(), reporting a link too busy to send without blocking as MQTT_PUBLISH_RESULT_BUSY.
  virtual MQTTPublishResult publish_result(const char *topic, const char *payload, size_t length, uint8_t qos,
                                           bool retain) {
    return this->publish(topic, payload, length, qos, retain) ? MQTTPublishResult::MQTT_PUBLISH_RESULT_SENT
                                                              : MQTTPublishResult::MQTT_PUBLISH_RESULT_FAILED;
  }
  /// Hand a QoS 1/2 message to the backend's own queue, sent once the link drains, for a publish that has no
  /// later resend. False when the backend has no such queue or cannot take it now.
  virtual bool queue_publish(const char * /*topic*/, const char * /*payload*/, size_t /*length*/, uint8_t /*qos*/,
                             bool /*retain*/) {
    return false;
  }
  /// Publish at QoS 1 or higher and keep the packet id, so publish_acknowledged() tells when the broker has
  /// confirmed it. Used for the shutdown message, whose connection is about to close.
  virtual bool publish_tracked(const MQTTMessage &message) = 0;
  /// Whether the broker has confirmed the message from the last publish_tracked().
  virtual bool publish_acknowledged() const = 0;

  virtual bool publish(const MQTTMessage &message) {
    return publish(message.topic.c_str(), message.payload.c_str(), message.payload.length(), message.qos,
                   message.retain);
  }

  // called from MQTTClient::loop()
  virtual void loop() {}
};

}  // namespace esphome::mqtt
#endif
