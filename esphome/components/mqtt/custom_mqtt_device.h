#pragma once

#include "esphome/core/defines.h"
#ifdef USE_MQTT

#include "esphome/core/component.h"
#include "mqtt_client.h"

namespace esphome::mqtt {

/** This class is a helper class for custom components that communicate using
 * MQTT. It has 5 helper functions that you can use (square brackets indicate optional):
 *
 *  - `subscribe(topic, function_pointer, [qos])`
 *  - `subscribe_json(topic, function_pointer, [qos])`
 *  - `publish(topic, payload, [qos], [retain])`
 *  - `publish_json(topic, payload_builder, [qos], [retain])`
 *  - `is_connected()`
 */
class CustomMQTTDevice {
 public:
  /** Subscribe to an MQTT topic with the given Quality of Service.
   *
   * Example:
   *
   * ```cpp
   * class MyCustomMQTTDevice : public Component, public mqtt:CustomMQTTDevice {
   *  public:
   *   void setup() override {
   *     subscribe("the/topic", &MyCustomMQTTDevice::on_message);
   *     pinMode(5, OUTPUT);
   *   }
   *
   *   // topic and payload parameters can be removed if not needed
   *   // e.g: void on_message() {
   *
   *   // Both views are valid only during the call; copy with .str() to keep them
   *   void on_message(StringRef topic, StringRef payload) {
   *     // do something with topic and payload
   *     if (payload == "ON") {
   *       digitalWrite(5, HIGH);
   *     } else {
   *       digitalWrite(5, LOW);
   *     }
   *   }
   * };
   * ```
   *
   * @tparam T A C++ template argument for determining the type of the callback.
   * @param topic The topic to subscribe to. Re-subscription on re-connects is automatically handled.
   * @param callback The callback (must be a class member) to subscribe with.
   * @param qos The Quality of Service to subscribe with. Defaults to 0.
   */
  // Remove before 2027.6.0
  template<typename T>
  ESPDEPRECATED(
      "Take StringRef arguments instead of const std::string &; use .str() to keep a copy. Removed in 2027.6.0",
      "2026.12.0")
  void subscribe(const std::string &topic, void (T::*callback)(const std::string &, const std::string &),
                 uint8_t qos = 0);

  // Remove before 2027.6.0
  template<typename T>
  ESPDEPRECATED(
      "Take StringRef arguments instead of const std::string &; use .str() to keep a copy. Removed in 2027.6.0",
      "2026.12.0")
  void subscribe(const std::string &topic, void (T::*callback)(const std::string &), uint8_t qos = 0);

  template<typename T> void subscribe(const std::string &topic, void (T::*callback)(), uint8_t qos = 0);

  /// With views of the topic and payload that are valid only during the call, so nothing is copied
  template<typename T>
  void subscribe(const std::string &topic, void (T::*callback)(StringRef, StringRef), uint8_t qos = 0);
  template<typename T> void subscribe(const std::string &topic, void (T::*callback)(StringRef), uint8_t qos = 0);

  /** Subscribe to an MQTT topic and call the callback if the payload can be decoded
   * as JSON with the given Quality of Service.
   *
   * Example:
   *
   * ```cpp
   * class MyCustomMQTTDevice : public Component, public mqtt:CustomMQTTDevice {
   *  public:
   *   void setup() override {
   *     subscribe_json("the/topic", &MyCustomMQTTDevice::on_json_message);
   *     pinMode(5, OUTPUT);
   *   }
   *
   *   // topic parameter can be remove if not needed:
   *   // e.g.: void on_json_message(JsonObject payload) {
   *
   *   void on_json_message(StringRef topic, JsonObject payload) {
   *     // do something with topic and payload
   *     if (payload["number"] == 1) {
   *       digitalWrite(5, HIGH);
   *     } else {
   *       digitalWrite(5, LOW);
   *     }
   *   }
   * };
   * ```
   *
   * @tparam T A C++ template argument for determining the type of the callback.
   * @param topic The topic to subscribe to. Re-subscription on re-connects is automatically handled.
   * @param callback The callback (must be a class member) to subscribe with.
   * @param qos The Quality of Service to subscribe with. Defaults to 0.
   */
  // Remove before 2027.6.0
  template<typename T>
  ESPDEPRECATED(
      "Take StringRef arguments instead of const std::string &; use .str() to keep a copy. Removed in 2027.6.0",
      "2026.12.0")
  void subscribe_json(const std::string &topic, void (T::*callback)(const std::string &, JsonObject), uint8_t qos = 0);

  template<typename T> void subscribe_json(const std::string &topic, void (T::*callback)(JsonObject), uint8_t qos = 0);
  /// As above, with a view of the topic that is valid only during the call
  template<typename T>
  void subscribe_json(const std::string &topic, void (T::*callback)(StringRef, JsonObject), uint8_t qos = 0);

  /** Publish an MQTT message with the given payload and QoS and retain settings.
   *
   * Example:
   *
   * ```cpp
   * void in_some_method() {
   *   publish("the/topic", "The Payload", 0, true);
   * }
   * ```
   *
   * @param topic The topic to publish to.
   * @param payload The payload to publish.
   * @param qos The Quality of Service to publish with. Defaults to 0
   * @param retain Whether to retain the message. Defaults to false.
   */
  bool publish(const std::string &topic, const std::string &payload, uint8_t qos = 0, bool retain = false);

  /** Publish an MQTT message with the given floating point number and number of decimals.
   *
   * Example:
   *
   * ```cpp
   * void in_some_method() {
   *   publish("the/topic", 1.0);
   *   // with two digits after the decimal point
   *   publish("the/topic", 1.0, 2);
   * }
   * ```
   *
   * @param topic The topic to publish to.
   * @param payload The payload to publish.
   * @param number_decimals The number of digits after the decimal point to round to, defaults to 3 digits.
   */
  bool publish(const std::string &topic, float value, int8_t number_decimals = 3);

  /** Publish an MQTT message with the given integer as payload.
   *
   * Example:
   *
   * ```cpp
   * void in_some_method() {
   *   publish("the/topic", 42);
   * }
   * ```
   *
   * @param topic The topic to publish to.
   * @param payload The payload to publish.
   */
  bool publish(const std::string &topic, int value);

  /** Publish a JSON-encoded MQTT message with the given Quality of Service and retain settings.
   *
   * Example:
   *
   * ```cpp
   * void in_some_method() {
   *   publish("the/topic", [=](JsonObject root) {
   *     root["the_key"] = "Hello World!";
   *   }, 0, false);
   * }
   * ```
   *
   * @param topic The topic to publish to.
   * @param payload The payload to publish.
   * @param qos The Quality of Service to publish with.
   * @param retain Whether to retain the message.
   */
  bool publish_json(const std::string &topic, const json::json_build_t &f, uint8_t qos, bool retain) {
    return global_mqtt_client->publish_json(topic, f, qos, retain);
  }
  template<json::JsonBuildCallable F> bool publish_json(const std::string &topic, F &&f, uint8_t qos, bool retain) {
    return global_mqtt_client->publish_json(topic, f, qos, retain);
  }

  /** Publish a JSON-encoded MQTT message.
   *
   * Example:
   *
   * ```cpp
   * void in_some_method() {
   *   publish("the/topic", [=](JsonObject root) {
   *     root["the_key"] = "Hello World!";
   *   });
   * }
   * ```
   *
   * @param topic The topic to publish to.
   * @param payload The payload to publish.
   */
  bool publish_json(const std::string &topic, const json::json_build_t &f) {
    return global_mqtt_client->publish_json(topic, f);
  }
  template<json::JsonBuildCallable F> bool publish_json(const std::string &topic, F &&f) {
    return global_mqtt_client->publish_json(topic, f);
  }

  /// Check whether the MQTT client is currently connected and messages can be published.
  bool is_connected();
};

template<typename T>
void CustomMQTTDevice::subscribe(const std::string &topic,
                                 void (T::*callback)(const std::string &, const std::string &), uint8_t qos) {
  auto *obj = static_cast<T *>(this);
  global_mqtt_client->subscribe(
      topic, [obj, callback](StringRef t, StringRef payload) { (obj->*callback)(t.str(), payload.str()); }, qos);
}
template<typename T>
void CustomMQTTDevice::subscribe(const std::string &topic, void (T::*callback)(const std::string &), uint8_t qos) {
  auto *obj = static_cast<T *>(this);
  global_mqtt_client->subscribe(
      topic, [obj, callback](StringRef, StringRef payload) { (obj->*callback)(payload.str()); }, qos);
}
template<typename T> void CustomMQTTDevice::subscribe(const std::string &topic, void (T::*callback)(), uint8_t qos) {
  auto *obj = static_cast<T *>(this);
  global_mqtt_client->subscribe(topic, [obj, callback](StringRef, StringRef) { (obj->*callback)(); }, qos);
}
template<typename T>
void CustomMQTTDevice::subscribe(const std::string &topic, void (T::*callback)(StringRef, StringRef), uint8_t qos) {
  auto *obj = static_cast<T *>(this);
  global_mqtt_client->subscribe(
      topic, [obj, callback](StringRef t, StringRef payload) { (obj->*callback)(t, payload); }, qos);
}
template<typename T>
void CustomMQTTDevice::subscribe(const std::string &topic, void (T::*callback)(StringRef), uint8_t qos) {
  auto *obj = static_cast<T *>(this);
  global_mqtt_client->subscribe(
      topic, [obj, callback](StringRef, StringRef payload) { (obj->*callback)(payload); }, qos);
}
template<typename T>
void CustomMQTTDevice::subscribe_json(const std::string &topic, void (T::*callback)(const std::string &, JsonObject),
                                      uint8_t qos) {
  auto *obj = static_cast<T *>(this);
  global_mqtt_client->subscribe_json(
      topic, [obj, callback](StringRef t, JsonObject root) { (obj->*callback)(t.str(), root); }, qos);
}
template<typename T>
void CustomMQTTDevice::subscribe_json(const std::string &topic, void (T::*callback)(JsonObject), uint8_t qos) {
  auto *obj = static_cast<T *>(this);
  global_mqtt_client->subscribe_json(
      topic, [obj, callback](StringRef, JsonObject root) { (obj->*callback)(root); }, qos);
}

template<typename T>
void CustomMQTTDevice::subscribe_json(const std::string &topic, void (T::*callback)(StringRef, JsonObject),
                                      uint8_t qos) {
  auto *obj = static_cast<T *>(this);
  global_mqtt_client->subscribe_json(
      topic, [obj, callback](StringRef t, JsonObject root) { (obj->*callback)(t, root); }, qos);
}

}  // namespace esphome::mqtt

#endif  // USE_MQTT
