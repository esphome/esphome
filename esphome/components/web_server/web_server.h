#pragma once

#include "list_entities.h"

#include "esphome/components/json/json_util.h"
#include "esphome/components/web_server_base/web_server_base.h"
#include "esphome/components/web_server_base/captive_dns.h"
// The host only builds sse_chunk.cpp for unit tests, but other tests can define USE_WEBSERVER there
#if defined(USE_WEBSERVER) && (defined(USE_ESP32) || defined(USE_ARDUINO))
#include "event_source.h"
#include "esphome/core/component.h"
#include "esphome/core/entity_base.h"
#include "esphome/core/entity_includes.h"
#include "esphome/core/helpers.h"
#include "esphome/core/progmem.h"
#include "esphome/core/string_ref.h"
#ifdef USE_LOGGER
#include "esphome/components/logger/logger.h"
#endif

#include <array>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#if USE_WEBSERVER_VERSION >= 2
extern const uint8_t ESPHOME_WEBSERVER_INDEX_HTML[] PROGMEM;
extern const size_t ESPHOME_WEBSERVER_INDEX_HTML_SIZE;
#endif

#ifdef USE_WEBSERVER_CSS_INCLUDE
extern const uint8_t ESPHOME_WEBSERVER_CSS_INCLUDE[] PROGMEM;
extern const size_t ESPHOME_WEBSERVER_CSS_INCLUDE_SIZE;
#endif

#ifdef USE_WEBSERVER_JS_INCLUDE
extern const uint8_t ESPHOME_WEBSERVER_JS_INCLUDE[] PROGMEM;
extern const size_t ESPHOME_WEBSERVER_JS_INCLUDE_SIZE;
#endif

namespace esphome::web_server {

// Every platform cuts a log event here: nothing a browser log view needs is longer, and it bounds
// the tail a stalled client keeps.
constexpr size_t LOG_EVENT_MAX_LEN = 512;

// Parameter names live in flash on ESP8266
using ParamNameType = ProgmemStr;

// All platforms need to defer actions to main loop thread.
// Multi-core platforms need this for thread safety.
// ESP8266 needs this because ESPAsyncWebServer callbacks run in "sys" context
// (SDK system context), not "cont" context (continuation/main loop). Calling
// yield() from sys context causes a panic in the Arduino core.
#define DEFER_ACTION(capture, action) this->defer([capture]() mutable { action; })

/// Result of matching a URL against an entity
struct EntityMatchResult {
  bool matched;          ///< True if entity matched the URL
  bool action_is_empty;  ///< True if no action/method segment in URL
};

/// Internal helper struct that is used to parse incoming URLs
struct UrlMatch {
  // User-provided so GCC stores the defaults instead of copying a constant, which is RAM on ESP8266
  UrlMatch() {}      // NOLINT(modernize-use-equals-default)
  StringRef domain;  ///< Domain within URL, for example "sensor"
  StringRef id;      ///< Entity name/id within URL, for example "Temperature"
  StringRef method;  ///< Method within URL, for example "turn_on"
#ifdef USE_DEVICES
  StringRef device_name;  ///< Device name within URL, empty for main device
#endif
  bool valid{false};             ///< Whether this match is valid
  bool include_internal{false};  ///< Whether internal entities may match, the web server's include_internal

  // Helper methods for string comparisons
  bool domain_equals(const char *str) const { return this->domain == str; }
  bool method_equals(const char *str) const { return this->method == str; }

#ifdef USE_ESP8266
  // Overloads for flash strings on ESP8266
  bool domain_equals(const __FlashStringHelper *str) const { return this->domain == str; }
  bool method_equals(const __FlashStringHelper *str) const { return this->method == str; }
#endif

  /// Match entity by name; internal entities match only if include_internal is set
  /// Returns EntityMatchResult with match status and whether action segment is empty
  EntityMatchResult match_entity(EntityBase *entity) const;
};

#ifdef USE_WEBSERVER_SORTING
/// A sorting group from the config
struct SortingGroup {
  ProgmemStringRef name;
  float weight;
};

/// The sorting of one entity; group is nullptr when the entity has no group
struct SortingEntity {
  const EntityBase *entity;
  const SortingGroup *group;
  float weight;
};

// Flash tables emitted by codegen; every field is a 32-bit word or made of them, so ESP8266 reads them directly
extern const std::array<SortingGroup, WEBSERVER_SORTING_GROUP_COUNT> SORTING_GROUPS;
extern const std::array<SortingEntity, WEBSERVER_SORTING_ENTITY_COUNT> SORTING_ENTITIES;
#endif

enum JsonDetail { DETAIL_ALL, DETAIL_STATE };

/** This class allows users to create a web server with their ESP nodes.
 *
 * Behind the scenes it's using AsyncWebServer to set up the server. It exposes 3 things:
 * an index page under '/' that's used to show a simple web interface (the css/js is hosted
 * by esphome.io by default), an event source under '/events' that automatically sends
 * all state updates in real time + the debug log. Lastly, there's an REST API available
 * under the '/light/...', '/sensor/...', ... URLs. A full documentation for this API
 * can be found under https://esphome.io/web-api/.
 */
class WebServer final : public Component, public AsyncWebHandler {
 public:
  WebServer(web_server_base::WebServerBase *base);

#if USE_WEBSERVER_VERSION == 1
  /** Set the URL to the CSS <link> that's sent to each client. Defaults to
   * https://oi.esphome.io/v1/webserver-v1.min.css
   *
   * @param css_url The url to the web server stylesheet.
   */
  void set_css_url(const char *css_url) { this->css_url_ = css_url; }

  /** Set the URL to the script that's embedded in the index page. Defaults to
   * https://oi.esphome.io/v1/webserver-v1.min.js
   *
   * @param js_url The url to the web server script.
   */
  void set_js_url(const char *js_url) { this->js_url_ = js_url; }
#endif

#ifdef USE_WEBSERVER_CSS_INCLUDE
  /** Set local path to the script that's embedded in the index page. Defaults to
   *
   * @param css_include Local path to web server script.
   */
  void set_css_include(const char *css_include) { this->css_include_ = css_include; }
#endif

#ifdef USE_WEBSERVER_JS_INCLUDE
  /** Set local path to the script that's embedded in the index page. Defaults to
   *
   * @param js_include Local path to web server script.
   */
  void set_js_include(const char *js_include) { this->js_include_ = js_include; }
#endif

  /** Determine whether internal components should be displayed on the web server.
   * Defaults to false.
   *
   * @param include_internal Whether internal components should be displayed.
   */
  void set_include_internal(bool include_internal) { include_internal_ = include_internal; }
  /** Set whether or not the webserver should expose the Log.
   *
   * @param expose_log.
   */
  void set_expose_log(bool expose_log) { this->expose_log_ = expose_log; }

  // ========== INTERNAL METHODS ==========
  // (In most use cases you won't need these)
  /// Setup the internal web server and register handlers.
  void setup() override;
  void loop() override;

  void dump_config() override;

#ifdef USE_LOGGER
  void on_log(uint8_t level, const char *tag, const char *message, size_t message_len);
#endif

  /// MQTT setup priority.
  float get_setup_priority() const override;

  /// Handle an index request under '/'.
  void handle_index_request(AsyncWebServerRequest *request);

#ifdef USE_WEBSERVER_CAPTIVE
  /// AP mode: DNS answers every name with the AP address and unknown URLs redirect to the interface.
  /// wifi calls start before setup(), so it may touch nothing but dns_ (enable_loop is a no-op then).
  void start_captive();
  void end_captive();
  bool is_captive() const { return this->dns_.is_running(); }
#endif

  /// Return the webserver configuration as JSON.
  json::SerializationBuffer<> get_config_json();

#ifdef USE_WEBSERVER_CSS_INCLUDE
  /// Handle included css request under '/0.css'.
  void handle_css_request(AsyncWebServerRequest *request);
#endif

#ifdef USE_WEBSERVER_JS_INCLUDE
  /// Handle included js request under '/0.js'.
  void handle_js_request(AsyncWebServerRequest *request);
#endif

#ifdef USE_WEBSERVER_PRIVATE_NETWORK_ACCESS
  // Handle Private Network Access CORS OPTIONS request
  void handle_pna_cors_request(AsyncWebServerRequest *request);
#endif

#ifdef USE_SENSOR
  void on_sensor_update(sensor::Sensor *obj);
  /// Handle a sensor request under '/sensor/<id>'.
  void handle_sensor_request(AsyncWebServerRequest *request, const UrlMatch &match);

  static void sensor_state_json_generator(WebServer *web_server, void *source, json::JsonBuilder &builder);
  static void sensor_all_json_generator(WebServer *web_server, void *source, json::JsonBuilder &builder);
#endif

#ifdef USE_SWITCH
  void on_switch_update(switch_::Switch *obj);

  /// Handle a switch request under '/switch/<id>/</turn_on/turn_off/toggle>'.
  void handle_switch_request(AsyncWebServerRequest *request, const UrlMatch &match);

  static void switch_state_json_generator(WebServer *web_server, void *source, json::JsonBuilder &builder);
  static void switch_all_json_generator(WebServer *web_server, void *source, json::JsonBuilder &builder);
#endif

#ifdef USE_BUTTON
  /// Handle a button request under '/button/<id>/press'.
  void handle_button_request(AsyncWebServerRequest *request, const UrlMatch &match);

  // Buttons are stateless, so there is no button_state_json_generator
  static void button_all_json_generator(WebServer *web_server, void *source, json::JsonBuilder &builder);
#endif

#ifdef USE_BINARY_SENSOR
  void on_binary_sensor_update(binary_sensor::BinarySensor *obj);

  /// Handle a binary sensor request under '/binary_sensor/<id>'.
  void handle_binary_sensor_request(AsyncWebServerRequest *request, const UrlMatch &match);

  static void binary_sensor_state_json_generator(WebServer *web_server, void *source, json::JsonBuilder &builder);
  static void binary_sensor_all_json_generator(WebServer *web_server, void *source, json::JsonBuilder &builder);
#endif

#ifdef USE_FAN
  void on_fan_update(fan::Fan *obj);

  /// Handle a fan request under '/fan/<id>/</turn_on/turn_off/toggle>'.
  void handle_fan_request(AsyncWebServerRequest *request, const UrlMatch &match);

  static void fan_state_json_generator(WebServer *web_server, void *source, json::JsonBuilder &builder);
  static void fan_all_json_generator(WebServer *web_server, void *source, json::JsonBuilder &builder);
#endif

#ifdef USE_LIGHT
  void on_light_update(light::LightState *obj);

  /// Handle a light request under '/light/<id>/</turn_on/turn_off/toggle>'.
  void handle_light_request(AsyncWebServerRequest *request, const UrlMatch &match);

  static void light_state_json_generator(WebServer *web_server, void *source, json::JsonBuilder &builder);
  static void light_all_json_generator(WebServer *web_server, void *source, json::JsonBuilder &builder);
#endif

#ifdef USE_TEXT_SENSOR
  void on_text_sensor_update(text_sensor::TextSensor *obj);

  /// Handle a text sensor request under '/text_sensor/<id>'.
  void handle_text_sensor_request(AsyncWebServerRequest *request, const UrlMatch &match);

  static void text_sensor_state_json_generator(WebServer *web_server, void *source, json::JsonBuilder &builder);
  static void text_sensor_all_json_generator(WebServer *web_server, void *source, json::JsonBuilder &builder);
#endif

#ifdef USE_COVER
  void on_cover_update(cover::Cover *obj);

  /// Handle a cover request under '/cover/<id>/<open/close/stop/set>'.
  void handle_cover_request(AsyncWebServerRequest *request, const UrlMatch &match);

  static void cover_state_json_generator(WebServer *web_server, void *source, json::JsonBuilder &builder);
  static void cover_all_json_generator(WebServer *web_server, void *source, json::JsonBuilder &builder);
#endif

#ifdef USE_NUMBER
  void on_number_update(number::Number *obj);
  /// Handle a number request under '/number/<id>'.
  void handle_number_request(AsyncWebServerRequest *request, const UrlMatch &match);

  static void number_state_json_generator(WebServer *web_server, void *source, json::JsonBuilder &builder);
  static void number_all_json_generator(WebServer *web_server, void *source, json::JsonBuilder &builder);
#endif

#ifdef USE_DATETIME_DATE
  void on_date_update(datetime::DateEntity *obj);
  /// Handle a date request under '/date/<id>'.
  void handle_date_request(AsyncWebServerRequest *request, const UrlMatch &match);

  static void date_state_json_generator(WebServer *web_server, void *source, json::JsonBuilder &builder);
  static void date_all_json_generator(WebServer *web_server, void *source, json::JsonBuilder &builder);
#endif

#ifdef USE_DATETIME_TIME
  void on_time_update(datetime::TimeEntity *obj);
  /// Handle a time request under '/time/<id>'.
  void handle_time_request(AsyncWebServerRequest *request, const UrlMatch &match);

  static void time_state_json_generator(WebServer *web_server, void *source, json::JsonBuilder &builder);
  static void time_all_json_generator(WebServer *web_server, void *source, json::JsonBuilder &builder);
#endif

#ifdef USE_DATETIME_DATETIME
  void on_datetime_update(datetime::DateTimeEntity *obj);
  /// Handle a datetime request under '/datetime/<id>'.
  void handle_datetime_request(AsyncWebServerRequest *request, const UrlMatch &match);

  static void datetime_state_json_generator(WebServer *web_server, void *source, json::JsonBuilder &builder);
  static void datetime_all_json_generator(WebServer *web_server, void *source, json::JsonBuilder &builder);
#endif

#ifdef USE_TEXT
  void on_text_update(text::Text *obj);
  /// Handle a text input request under '/text/<id>'.
  void handle_text_request(AsyncWebServerRequest *request, const UrlMatch &match);

  static void text_state_json_generator(WebServer *web_server, void *source, json::JsonBuilder &builder);
  static void text_all_json_generator(WebServer *web_server, void *source, json::JsonBuilder &builder);
#endif

#ifdef USE_SELECT
  void on_select_update(select::Select *obj);
  /// Handle a select request under '/select/<id>'.
  void handle_select_request(AsyncWebServerRequest *request, const UrlMatch &match);

  static void select_state_json_generator(WebServer *web_server, void *source, json::JsonBuilder &builder);
  static void select_all_json_generator(WebServer *web_server, void *source, json::JsonBuilder &builder);
#endif

#ifdef USE_CLIMATE
  void on_climate_update(climate::Climate *obj);
  /// Handle a climate request under '/climate/<id>'.
  void handle_climate_request(AsyncWebServerRequest *request, const UrlMatch &match);

  static void climate_state_json_generator(WebServer *web_server, void *source, json::JsonBuilder &builder);
  static void climate_all_json_generator(WebServer *web_server, void *source, json::JsonBuilder &builder);
#endif

#ifdef USE_LOCK
  void on_lock_update(lock::Lock *obj);

  /// Handle a lock request under '/lock/<id>/</lock/unlock/open>'.
  void handle_lock_request(AsyncWebServerRequest *request, const UrlMatch &match);

  static void lock_state_json_generator(WebServer *web_server, void *source, json::JsonBuilder &builder);
  static void lock_all_json_generator(WebServer *web_server, void *source, json::JsonBuilder &builder);
#endif

#ifdef USE_VALVE
  void on_valve_update(valve::Valve *obj);

  /// Handle a valve request under '/valve/<id>/<open/close/stop/set>'.
  void handle_valve_request(AsyncWebServerRequest *request, const UrlMatch &match);

  static void valve_state_json_generator(WebServer *web_server, void *source, json::JsonBuilder &builder);
  static void valve_all_json_generator(WebServer *web_server, void *source, json::JsonBuilder &builder);
#endif

#ifdef USE_ALARM_CONTROL_PANEL
  void on_alarm_control_panel_update(alarm_control_panel::AlarmControlPanel *obj);

  /// Handle a alarm_control_panel request under '/alarm_control_panel/<id>'.
  void handle_alarm_control_panel_request(AsyncWebServerRequest *request, const UrlMatch &match);

  static void alarm_control_panel_state_json_generator(WebServer *web_server, void *source, json::JsonBuilder &builder);
  static void alarm_control_panel_all_json_generator(WebServer *web_server, void *source, json::JsonBuilder &builder);
#endif

#ifdef USE_WATER_HEATER
  void on_water_heater_update(water_heater::WaterHeater *obj);

  /// Handle a water_heater request under '/water_heater/<id>/<mode/set>'.
  void handle_water_heater_request(AsyncWebServerRequest *request, const UrlMatch &match);

  static void water_heater_state_json_generator(WebServer *web_server, void *source, json::JsonBuilder &builder);
  static void water_heater_all_json_generator(WebServer *web_server, void *source, json::JsonBuilder &builder);
#endif

#ifdef USE_INFRARED
  /// Handle an infrared request under '/infrared/<id>/transmit'.
  void handle_infrared_request(AsyncWebServerRequest *request, const UrlMatch &match);

  static void infrared_all_json_generator(WebServer *web_server, void *source, json::JsonBuilder &builder);
#endif
#ifdef USE_RADIO_FREQUENCY
  /// Handle a radio frequency request under '/radio_frequency/<id>/transmit'.
  void handle_radio_frequency_request(AsyncWebServerRequest *request, const UrlMatch &match);

  static void radio_frequency_all_json_generator(WebServer *web_server, void *source, json::JsonBuilder &builder);
#endif

#ifdef USE_MEDIA_PLAYER
  // Not exposed over HTTP; the stub only satisfies ControllerContract
  void on_media_player_update(media_player::MediaPlayer *) {}
#endif

#ifdef USE_EVENT
  void on_event(event::Event *obj);

  static void event_state_json_generator(WebServer *web_server, void *source, json::JsonBuilder &builder);
  static void event_all_json_generator(WebServer *web_server, void *source, json::JsonBuilder &builder);

  /// Handle a event request under '/event<id>'.
  void handle_event_request(AsyncWebServerRequest *request, const UrlMatch &match);
#endif

#ifdef USE_UPDATE
  void on_update(update::UpdateEntity *obj);

  /// Handle a update request under '/update/<id>'.
  void handle_update_request(AsyncWebServerRequest *request, const UrlMatch &match);

  static void update_state_json_generator(WebServer *web_server, void *source, json::JsonBuilder &builder);
  static void update_all_json_generator(WebServer *web_server, void *source, json::JsonBuilder &builder);
#endif

  /// Override the web handler's canHandle method.
  bool canHandle(AsyncWebServerRequest *request) const override;
  /// Override the web handler's handleRequest method.
  void handleRequest(AsyncWebServerRequest *request) override;
  /// This web handle is not trivial.
  bool isRequestHandlerTrivial() const override;  // NOLINT(readability-identifier-naming)

  bool include_internal_{false};

 protected:
  // Declared here so it packs into the padding after include_internal_
  bool expose_log_{true};

  // Out of line so the per-domain update callbacks stay small
  // source stays the concrete entity pointer, since the generators cast it back to that type
  template<typename T> void send_state_event_(T *obj, message_generator_t *generator) {
    this->send_state_event_(obj, static_cast<const EntityBase *>(obj), generator);
  }
  void send_state_event_(void *source, const EntityBase *entity, message_generator_t *generator);

  void add_sorting_info_(JsonObject &root, EntityBase *entity);

#ifdef USE_LIGHT
  // Helper to parse and apply a float parameter with optional scaling
  template<typename T, typename Ret>
  void parse_light_param_(AsyncWebServerRequest *request, ParamNameType param_name, T &call, Ret (T::*setter)(float),
                          float scale = 1.0f) {
    auto value = parse_number<float>(request->arg(param_name).c_str());
    if (value.has_value()) {
      (call.*setter)(*value / scale);
    }
  }

  // Helper to parse and apply a uint32_t parameter with optional scaling
  template<typename T, typename Ret>
  void parse_light_param_uint_(AsyncWebServerRequest *request, ParamNameType param_name, T &call,
                               Ret (T::*setter)(uint32_t), uint32_t scale = 1) {
    auto value = parse_number<uint32_t>(request->arg(param_name).c_str());
    if (value.has_value()) {
      (call.*setter)(*value * scale);
    }
  }
#endif

  // Generic helper to parse and apply a numeric parameter
  template<typename NumT, typename T, typename Ret>
  void parse_num_param_(AsyncWebServerRequest *request, ParamNameType param_name, T &call, Ret (T::*setter)(NumT)) {
    auto value = parse_number<NumT>(request->arg(param_name).c_str());
    if (value.has_value()) {
      (call.*setter)(*value);
    }
  }

  // Generic helper to parse and apply a string parameter using const char* setter (avoids std::string allocation)
  template<typename T, typename Ret>
  void parse_cstr_param_(AsyncWebServerRequest *request, ParamNameType param_name, T &call,
                         Ret (T::*setter)(const char *, size_t)) {
    if (request->hasArg(param_name)) {
      const auto &value = request->arg(param_name);
      (call.*setter)(value.c_str(), value.length());
    }
  }

  // Generic helper to parse and apply a bool parameter
  // Accepts: "on", "true", "1" (case-insensitive) as true
  // Accepts: "off", "false", "0" (case-insensitive) as false
  // Invalid values are ignored (setter not called)
  template<typename T, typename Ret>
  void parse_bool_param_(AsyncWebServerRequest *request, ParamNameType param_name, T &call, Ret (T::*setter)(bool)) {
    const auto &param_value = request->arg(param_name);
    // Arduino String has isEmpty() not empty(), use length() for cross-platform compatibility
    if (param_value.length() > 0) {  // NOLINT(readability-container-size-empty)
      // First check on/off (default), then true/false (custom)
      auto val = parse_on_off(param_value.c_str());
      if (val == PARSE_NONE) {
        val = parse_on_off(param_value.c_str(), "true", "false");
      }
      if (val == PARSE_ON || param_value == "1") {
        (call.*setter)(true);
      } else if (val == PARSE_OFF || param_value == "0") {
        (call.*setter)(false);
      }
      // PARSE_NONE/PARSE_TOGGLE: ignore invalid values
    }
  }

  void __attribute__((noinline, cold)) send_ping_(uint32_t now);

  web_server_base::WebServerBase *base_;
  AsyncEventSource events_;
  RateLimiter<10000> ping_;
#ifdef USE_WEBSERVER_CAPTIVE
  void handle_not_found_(AsyncWebServerRequest *request);
  web_server_base::CaptiveDNS dns_;
#endif

#if USE_WEBSERVER_VERSION == 1
  const char *css_url_{nullptr};
  const char *js_url_{nullptr};
#endif
#ifdef USE_WEBSERVER_CSS_INCLUDE
  const char *css_include_{nullptr};
#endif
#ifdef USE_WEBSERVER_JS_INCLUDE
  const char *js_include_{nullptr};
#endif

 private:
#ifdef USE_SENSOR
  void sensor_json_(sensor::Sensor *obj, float value, JsonDetail start_config, json::JsonBuilder &builder);
#endif
#ifdef USE_SWITCH
  void switch_json_(switch_::Switch *obj, bool value, JsonDetail start_config, json::JsonBuilder &builder);
#endif
#ifdef USE_BUTTON
  void button_json_(button::Button *obj, JsonDetail start_config, json::JsonBuilder &builder);
#endif
#ifdef USE_BINARY_SENSOR
  void binary_sensor_json_(binary_sensor::BinarySensor *obj, bool value, JsonDetail start_config,
                           json::JsonBuilder &builder);
#endif
#ifdef USE_FAN
  void fan_json_(fan::Fan *obj, JsonDetail start_config, json::JsonBuilder &builder);
#endif
#ifdef USE_LIGHT
  void light_json_(light::LightState *obj, JsonDetail start_config, json::JsonBuilder &builder);
#endif
#ifdef USE_TEXT_SENSOR
  void text_sensor_json_(text_sensor::TextSensor *obj, const std::string &value, JsonDetail start_config,
                         json::JsonBuilder &builder);
#endif
#ifdef USE_COVER
  void cover_json_(cover::Cover *obj, JsonDetail start_config, json::JsonBuilder &builder);
#endif
#ifdef USE_NUMBER
  void number_json_(number::Number *obj, JsonDetail start_config, json::JsonBuilder &builder);
#endif
#ifdef USE_DATETIME_DATE
  void date_json_(datetime::DateEntity *obj, JsonDetail start_config, json::JsonBuilder &builder);
#endif
#ifdef USE_DATETIME_TIME
  void time_json_(datetime::TimeEntity *obj, JsonDetail start_config, json::JsonBuilder &builder);
#endif
#ifdef USE_DATETIME_DATETIME
  void datetime_json_(datetime::DateTimeEntity *obj, JsonDetail start_config, json::JsonBuilder &builder);
#endif
#ifdef USE_TEXT
  void text_json_(text::Text *obj, const std::string &value, JsonDetail start_config, json::JsonBuilder &builder);
#endif
#ifdef USE_SELECT
  void select_json_(select::Select *obj, StringRef value, JsonDetail start_config, json::JsonBuilder &builder);
#endif
#ifdef USE_CLIMATE
  void climate_json_(climate::Climate *obj, JsonDetail start_config, json::JsonBuilder &builder);
#endif
#ifdef USE_LOCK
  void lock_json_(lock::Lock *obj, lock::LockState value, JsonDetail start_config, json::JsonBuilder &builder);
#endif
#ifdef USE_VALVE
  void valve_json_(valve::Valve *obj, JsonDetail start_config, json::JsonBuilder &builder);
#endif
#ifdef USE_ALARM_CONTROL_PANEL
  void alarm_control_panel_json_(alarm_control_panel::AlarmControlPanel *obj,
                                 alarm_control_panel::AlarmControlPanelState value, JsonDetail start_config,
                                 json::JsonBuilder &builder);
#endif
#ifdef USE_EVENT
  void event_json_(event::Event *obj, StringRef event_type, JsonDetail start_config, json::JsonBuilder &builder);
#endif
#ifdef USE_WATER_HEATER
  void water_heater_json_(water_heater::WaterHeater *obj, JsonDetail start_config, json::JsonBuilder &builder);
#endif
#if defined(USE_INFRARED) || defined(USE_RADIO_FREQUENCY)
  /// GET and POST '/<domain>/<id>/transmit' of infrared and radio_frequency entities, which differ only in the
  /// name and setter of the frequency parameter
  template<auto SET_FREQUENCY, typename Entities>
  void handle_ir_rf_request_(AsyncWebServerRequest *request, const UrlMatch &match, const Entities &entities,
                             ParamNameType frequency_param);
  struct IrRfTransmitArgs {
#ifdef USE_ESP32
    // arg() returns its own copy on ESP-IDF, so the payload is taken over instead of copied again
    std::string data;
    std::string take_data() { return std::move(this->data); }
    bool has_data() const { return !this->data.empty(); }
#else
    // Points into the request's argument, valid until the handler returns
    const char *data{};
    size_t data_len{};
    std::string take_data() const { return {this->data, this->data_len}; }
    bool has_data() const { return this->data_len != 0; }
#endif
    optional<uint32_t> frequency;
    uint32_t repeat_count{};
  };
  using IrRfJsonFn = void (*)(WebServer *, ir_rf_base::IrRfEntity *, JsonDetail, json::JsonBuilder &);
  /// Answers a request for a matched entity; returns true, after answering 200, when the caller must queue the
  /// transmit described by args
  bool ir_rf_request_(AsyncWebServerRequest *request, const UrlMatch &match, bool action_is_empty,
                      ir_rf_base::IrRfEntity *obj, ParamNameType frequency_param, IrRfTransmitArgs &args,
                      IrRfJsonFn json_fn);
  JsonObject ir_rf_common_json_(ir_rf_base::IrRfEntity *obj, ProgmemStr domain, JsonDetail start_config,
                                json::JsonBuilder &builder);
#endif
#ifdef USE_INFRARED
  void ir_rf_json_(infrared::Infrared *obj, JsonDetail start_config, json::JsonBuilder &builder);
#endif
#ifdef USE_RADIO_FREQUENCY
  void ir_rf_json_(radio_frequency::RadioFrequency *obj, JsonDetail start_config, json::JsonBuilder &builder);
#endif
#ifdef USE_UPDATE
  void update_json_(update::UpdateEntity *obj, JsonDetail start_config, json::JsonBuilder &builder);
#endif
};

#ifdef USE_WEBSERVER_CAPTIVE
extern WebServer *global_web_server;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
#endif

}  // namespace esphome::web_server
#endif
