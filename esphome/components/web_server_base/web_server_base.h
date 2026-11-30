#pragma once
#include "esphome/core/defines.h"
#if defined(USE_NETWORK) && !defined(USE_ZEPHYR) && !defined(USE_HOST)
#include <vector>

#include "esphome/core/helpers.h"
#include "esphome/core/progmem.h"
#include "esphome/core/string_ref.h"
#include "origin.h"

#if USE_ESP32
#include "esphome/core/hal.h"
#include "esphome/components/web_server_idf/web_server_idf.h"
#else
// The library's ESP8266 send_P() calls its own deprecated beginResponse_P()
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#include <ESPAsyncWebServer.h>
#pragma GCC diagnostic pop
#endif

#if USE_ESP32
using PlatformString = std::string;
#elif USE_ARDUINO
using PlatformString = String;
#endif

namespace esphome::web_server_base {

class WebServerBase;
extern WebServerBase *global_web_server_base;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

#ifdef USE_ESP32
/// A request parameter's value, found with one lookup and decoded into the object itself
using RequestArg = AsyncWebServerRequest::ArgValue;
/// For a helper with one caller that holds a RequestArg: out of line on ESP-IDF, so the value's buffer is not part of
/// the caller's stack frame, and left to the compiler elsewhere, where an extra call level only adds stack
#define ESPHOME_REQUEST_ARG_HELPER __attribute__((noinline))
#else
#define ESPHOME_REQUEST_ARG_HELPER
/// A request parameter's value, found with one lookup; ESPAsyncWebServer already holds it
class RequestArg final {
 public:
  ESPHOME_ALWAYS_INLINE RequestArg(AsyncWebServerRequest *request, ProgmemStr name) : RequestArg(find(request, name)) {}

  bool has_value() const { return this->value_ != nullptr; }
  /// Only valid when has_value()
  const char *c_str() const { return this->value_; }
  /// 0 when absent; a NUL in the value ends it
  size_t size() const { return this->size_; }
  /// For comparisons; its size is 0 when absent
  StringRef ref() const { return {this->value_, this->size_}; }

 protected:
  RequestArg(const char *value, size_t size) : value_(value), size_(size) {}
  // Returned in registers: the value takes no stack in the caller, which can then tail-call its parser
  static RequestArg find(AsyncWebServerRequest *request, ProgmemStr name);

  const char *value_;
  size_t size_;
};
#endif

namespace internal {

class MiddlewareHandler : public AsyncWebHandler {
 public:
  MiddlewareHandler(AsyncWebHandler *next) : next_(next) {}

  bool canHandle(AsyncWebServerRequest *request) const override { return next_->canHandle(request); }
  void handleRequest(AsyncWebServerRequest *request) override { next_->handleRequest(request); }
  void handleUpload(AsyncWebServerRequest *request, const PlatformString &filename, size_t index, uint8_t *data,
                    size_t len, bool final) override {
    next_->handleUpload(request, filename, index, data, len, final);
  }
  void handleBody(AsyncWebServerRequest *request, uint8_t *data, size_t len, size_t index, size_t total) override {
    next_->handleBody(request, data, len, index, total);
  }
  bool isRequestHandlerTrivial() const override { return next_->isRequestHandlerTrivial(); }

 protected:
  AsyncWebHandler *next_;
};

#ifdef USE_WEBSERVER_AUTH
// All fields point to string literals in generated code; nothing is copied.
struct Credentials {
#if USE_ESP32 || defined(USE_WEBSERVER_AUTH_DIGEST)
  const char *username{nullptr};
  const char *password{nullptr};
  bool is_set() const { return username != nullptr; }
#else
  // base64("username:password"), precomputed at codegen time. Used by every non-ESP32 basic
  // auth build. The ESP8266 and RP2040 core libb64 wraps base64 output every 72 chars, so
  // letting the library encode and compare fails for long credentials; instead the header
  // payload is compared against this hash.
  const char *basic_auth_hash{nullptr};
  bool is_set() const { return basic_auth_hash != nullptr; }
#endif
};
#endif

// Wraps every handler added through WebServerBase::add_handler(): rejects cross-origin browser
// requests the origin policy does not allow, then checks credentials when auth is configured.
// It holds only the next handler; the policy lives in global_web_server_base.
class GuardMiddlewareHandler : public MiddlewareHandler {
 public:
  using MiddlewareHandler::MiddlewareHandler;

  void handleRequest(AsyncWebServerRequest *request) override;
  void handleUpload(AsyncWebServerRequest *request, const PlatformString &filename, size_t index, uint8_t *data,
                    size_t len, bool final) override;
  void handleBody(AsyncWebServerRequest *request, uint8_t *data, size_t len, size_t index, size_t total) override;

 protected:
  // Upload and body chunks arrive before handleRequest(), which sends the 403 for a rejected origin.
  bool check_chunk_(AsyncWebServerRequest *request, size_t index);
  bool check_origin_(AsyncWebServerRequest *request);
  // Always true when auth is not compiled in.
  bool check_auth_(AsyncWebServerRequest *request);

  // Request whose first chunk passed the checks; see check_chunk_().
  const AsyncWebServerRequest *passed_{nullptr};
};

}  // namespace internal

class WebServerBase final {
 public:
  // The AsyncWebServer is created once and intentionally never deleted: on Arduino
  // platforms ESPAsyncWebServer owns its registered handlers, so destroying it would
  // also destroy live components (e.g. the captive portal) out from under us.
  // init()/deinit() refcount users and start/stop the listener; handlers are
  // registered once at creation and survive listener restarts.
  void init() {
    this->initialized_++;
    if (this->server_ != nullptr) {
      if (this->initialized_ == 1) {
        // Restart the listener after a previous deinit()
        this->server_->begin();
      }
      return;
    }
    this->server_ = new AsyncWebServer(this->port_);
#if defined(USE_ESP32) && defined(USE_WEBSERVER_SSL)
    this->server_->set_ssl_credentials(this->ssl_certificate_, this->ssl_private_key_);
#endif
    // All content is controlled and created by user - so allowing all origins is fine here.
    // NOTE: Currently 1 header. If more are added, update in __init__.py:
    //   cg.add_define("WEB_SERVER_DEFAULT_HEADERS_COUNT", 1)
    DefaultHeaders::Instance().addHeader(ESPHOME_F("Access-Control-Allow-Origin"), ESPHOME_F("*"));
    this->server_->begin();

    for (auto *handler : this->handlers_)
      this->server_->addHandler(handler);
  }
  void deinit() {
    if (this->initialized_ == 0)
      return;  // unbalanced deinit()
    this->initialized_--;
    if (this->initialized_ == 0) {
      this->server_->end();
    }
  }
  AsyncWebServer *get_server() const { return this->server_; }

#ifdef USE_WEBSERVER_AUTH
#if USE_ESP32 || defined(USE_WEBSERVER_AUTH_DIGEST)
  void set_auth_username(const char *auth_username) { credentials_.username = auth_username; }
  void set_auth_password(const char *auth_password) { credentials_.password = auth_password; }
#else
  void set_auth_basic_hash(const char *hash) { credentials_.basic_auth_hash = hash; }
#endif
#endif
#ifdef USE_WEBSERVER_ALLOWED_ORIGINS
  /** Set the extra origins browsers may make cross-origin requests from, for every handler added
   * through add_handler(). Requests without an Origin header and same-origin requests are always
   * allowed. Each entry must exactly match the browser's Origin header ("scheme://host[:port]");
   * "*" is not an entry here, codegen turns it into USE_WEBSERVER_ALLOW_ANY_ORIGIN instead.
   *
   * @param origins nullptr-terminated table of allowed origins; must outlive the server.
   */
  void set_allowed_origins(const char *const *origins) { this->allowed_origins_ = origins; }
#endif

  void add_handler(AsyncWebHandler *handler);
  /**
   * WARNING: Registers a handler that bypasses the auth and origin middleware.
   *
   * This should only be used for endpoints that are intentionally unauthenticated
   * (for example, captive portal or very limited-status endpoints). For normal
   * endpoints that should respect web server authentication, use add_handler().
   * The origin check is skipped too, so a captive portal-only build carries none of it;
   * the portal's own pages are same-origin and the OS probes send no Origin.
   */
  void add_handler_without_auth(AsyncWebHandler *handler);

  void set_port(uint16_t port) { port_ = port; }
  uint16_t get_port() const { return port_; }

#if defined(USE_ESP32) && defined(USE_WEBSERVER_SSL)
  /// PEM certificate and key for HTTPS. Not copied: they must stay valid. Set them, like the port, before init().
  void set_ssl_credentials(const char *certificate, const char *private_key) {
    this->ssl_certificate_ = certificate;
    this->ssl_private_key_ = private_key;
    if (this->server_ != nullptr)
      this->server_->set_ssl_credentials(certificate, private_key);  // used at the next init()
  }
#endif

 protected:
#if defined(USE_ESP32) && defined(USE_WEBSERVER_SSL)
  const char *ssl_certificate_{nullptr};
  const char *ssl_private_key_{nullptr};
#endif
  uint8_t initialized_{0};
  uint16_t port_{80};  // Keep in sync with DEFAULT_PORT in web_server/__init__.py
  AsyncWebServer *server_{nullptr};
  std::vector<AsyncWebHandler *> handlers_;
#ifdef USE_WEBSERVER_AUTH
  internal::Credentials credentials_;
#endif
#ifdef USE_WEBSERVER_ALLOWED_ORIGINS
  const char *const *allowed_origins_{nullptr};
#endif

  friend class internal::GuardMiddlewareHandler;
};

}  // namespace esphome::web_server_base
#endif  // USE_NETWORK && !USE_ZEPHYR
