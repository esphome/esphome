#pragma once
#include "esphome/core/defines.h"
#if defined(USE_ESP32) && defined(USE_OPENTHREAD_BORDER_ROUTER)

#include "esphome/components/web_server_base/web_server_base.h"
#include "esphome/core/component.h"

namespace esphome::openthread_rest {

/** Read-only part of the OpenThread Border Router REST API that Home Assistant uses.
 *
 * The API was defined by ot-br-posix, the OpenThread project's border router for Linux. Paths and JSON follow
 * version 0.6.0 of its description:
 * https://github.com/openthread/ot-br-posix/blob/main/src/rest/openapi.yaml
 * Espressif's ESP-IDF border router, esp-thread-br, serves a compatible API:
 * https://github.com/espressif/esp-thread-br/blob/main/components/esp_ot_br_server/src/openapi.yaml
 *
 * Requests are answered on the HTTP server's task; OpenThread is only read under its lock.
 */
class OpenThreadRest final : public Component, public AsyncWebHandler {
 public:
  explicit OpenThreadRest(web_server_base::WebServerBase *base) : base_(base) {}

  void setup() override;
  void dump_config() override;
  // After the network interfaces, like the other users of the web server
  float get_setup_priority() const override { return setup_priority::WIFI - 1.0f; }

  bool canHandle(AsyncWebServerRequest *request) const override;
  void handleRequest(AsyncWebServerRequest *request) override;

 protected:
  using get_handler_t = void (*)(AsyncWebServerRequest *request);
  struct Route {
    const char *path;
    get_handler_t get;
  };
  static const Route ROUTES[];

  static const Route *find_route(AsyncWebServerRequest *request);

  web_server_base::WebServerBase *base_;
};

}  // namespace esphome::openthread_rest
#endif
