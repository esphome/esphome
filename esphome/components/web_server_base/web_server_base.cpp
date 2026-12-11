#include "web_server_base.h"

#include <cstring>

#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"

#if defined(USE_NETWORK) && !defined(USE_ZEPHYR) && !defined(USE_HOST)

namespace esphome::web_server_base {

WebServerBase *global_web_server_base = nullptr;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

#if defined(USE_WEBSERVER_ALLOWED_ORIGINS) || !defined(USE_WEBSERVER_ALLOW_ANY_ORIGIN)
// Not inlined, so its header copies leave the stack before the wrapped handler runs
static bool __attribute__((noinline)) is_request_origin_allowed(AsyncWebServerRequest *request,
                                                                const char *const *allowed) {
#ifdef USE_ESP32
  // Stack copies: the IDF server only hands out header values by copy
  char origin[MAX_ORIGIN_LENGTH + 1];
  const size_t origin_len = request->get_header_to("Origin", origin);
  if (origin_len == 0)
    return true;
  // Longer than codegen lets a configured entry be
  if (origin_len == SIZE_MAX)
    return false;
  char host[MAX_ORIGIN_LENGTH + 1];
  size_t host_len = request->get_header_to("Host", host);
  // A Host that does not fit means an Origin longer than the buffer, already handled above
  if (host_len == SIZE_MAX)
    host_len = 0;
  return is_origin_allowed(origin, origin_len, host, host_len, allowed);
#else
  // Names copied to the stack: the library's flash-string lookup copies them to the heap instead
  static constexpr char ORIGIN[] PROGMEM = "Origin";
  static constexpr char HOST[] PROGMEM = "Host";
  char name[sizeof(ORIGIN)];
  static_assert(sizeof(HOST) <= sizeof(name));
  const AsyncWebHeader *origin = request->getHeader(ESPHOME_strncpy_P(name, ORIGIN, sizeof(name)));
  if (origin == nullptr)
    return true;
  const AsyncWebHeader *host = request->getHeader(ESPHOME_strncpy_P(name, HOST, sizeof(name)));
  return is_origin_allowed(origin->value().c_str(), origin->value().length(),
                           host != nullptr ? host->value().c_str() : nullptr,
                           host != nullptr ? host->value().length() : 0, allowed);
#endif
}
#endif

#ifndef USE_ESP32
// Inline: strcmp_P adds a call level to every lookup
static inline bool ESPHOME_ALWAYS_INLINE name_equals_p(const char *str, ProgmemStr name) {
  const auto *wanted = reinterpret_cast<const uint8_t *>(name);
  for (size_t pos = 0;; pos++) {
    const char c = static_cast<char>(progmem_read_byte(wanted + pos));
    if (c != str[pos])
      return false;
    if (c == '\0')
      return true;
  }
}

RequestArg RequestArg::find(AsyncWebServerRequest *request, ProgmemStr name) {
  // The library's flash-name lookups copy the name to a heap String
  const AsyncWebParameter *param;
  for (size_t i = 0; (param = request->getParam(i)) != nullptr; i++) {
    if (name_equals_p(param->name().c_str(), name)) {
      const char *value = param->value().c_str();
      // Stop at a NUL, as on ESP-IDF
      return {value, strnlen(value, param->value().length())};
    }
  }
  return {nullptr, size_t{0}};
}
#endif

namespace internal {

bool GuardMiddlewareHandler::check_auth_(AsyncWebServerRequest *request) {
#ifdef USE_WEBSERVER_AUTH
  const Credentials &credentials = global_web_server_base->credentials_;
  if (!credentials.is_set())
    return true;
  // The scheme is chosen at build time (USE_WEBSERVER_AUTH_DIGEST); the unused path is
  // compiled out. On ESP32 our own server picks the scheme internally.
#if USE_ESP32 || defined(USE_WEBSERVER_AUTH_DIGEST)
  bool success = request->authenticate(credentials.username, credentials.password);
#else
  // Checked here, not with the library's authenticate()/requestAuthentication(): those also link its
  // Digest code, since the scheme is only known at run time there
  const String &challenge = request->authChallenge();
  const size_t hash_len = strlen(credentials.basic_auth_hash);
  const bool success = request->authType() == AsyncAuthType::AUTH_BASIC && challenge.length() == hash_len &&
                       constant_time_equals(reinterpret_cast<const uint8_t *>(challenge.c_str()),
                                            reinterpret_cast<const uint8_t *>(credentials.basic_auth_hash), hash_len);
#endif
  if (!success) {
#if USE_ESP32
    request->requestAuthentication();
#else
    // Every upload or body chunk is checked; the first rejection already answered.
    if (request->isSent())
      return false;
    // ESPAsyncWebServer holds a response until the whole body has arrived, so a rejected upload
    // would be read to the end first. A paused request sends its response at once.
    request->pause();
#ifdef USE_WEBSERVER_AUTH_DIGEST
    request->requestAuthentication(nullptr, true);
#else
    // The challenge the library sent, with the strings kept in flash on ESP8266
    AsyncWebServerResponse *response = request->beginResponse(401);
    response->addHeader(String(F("WWW-Authenticate")), String(F("Basic realm=\"Login Required\"")));
    request->send(response);
#endif
#endif
  }
  return success;
#else
  return true;
#endif
}

bool GuardMiddlewareHandler::check_origin_(AsyncWebServerRequest *request) {
  // Codegen never sets both defines
#if defined(USE_WEBSERVER_ALLOWED_ORIGINS)
  return is_request_origin_allowed(request, global_web_server_base->allowed_origins_);
#elif defined(USE_WEBSERVER_ALLOW_ANY_ORIGIN)
  return true;
#else
  return is_request_origin_allowed(request, nullptr);
#endif
}

bool GuardMiddlewareHandler::check_chunk_(AsyncWebServerRequest *request, size_t index) {
  // Every chunk is gated, but only the first of a request pays for the header copies and digest.
  // A request always starts at index 0, so a new request reusing a freed request's address is
  // checked again; an interleaved request has another address; a rejected one never sets passed_.
  if (index != 0 && request == this->passed_)
    return true;
  if (!this->check_origin_(request) || !this->check_auth_(request)) {
    this->passed_ = nullptr;
    return false;
  }
  this->passed_ = request;
  return true;
}

void GuardMiddlewareHandler::handleRequest(AsyncWebServerRequest *request) {
  this->passed_ = nullptr;
  if (!this->check_origin_(request)) {
    request->send(403);
    return;
  }
  if (this->check_auth_(request))
    MiddlewareHandler::handleRequest(request);
}

void GuardMiddlewareHandler::handleUpload(AsyncWebServerRequest *request, const PlatformString &filename, size_t index,
                                          uint8_t *data, size_t len, bool final) {
  // A handler that buffers chunks never sees one from a rejected request
  if (!this->check_chunk_(request, index))
    return;
  MiddlewareHandler::handleUpload(request, filename, index, data, len, final);
}

void GuardMiddlewareHandler::handleBody(AsyncWebServerRequest *request, uint8_t *data, size_t len, size_t index,
                                        size_t total) {
  if (!this->check_chunk_(request, index))
    return;
  MiddlewareHandler::handleBody(request, data, len, index, total);
}

}  // namespace internal

void WebServerBase::add_handler(AsyncWebHandler *handler) {
  this->add_handler_without_auth(new internal::GuardMiddlewareHandler(handler));
}

void WebServerBase::add_handler_without_auth(AsyncWebHandler *handler) {
  if (this->server_ == nullptr) {
#ifdef USE_WEBSERVER_BASE_PENDING_HANDLER
    if (this->pending_handler_ == nullptr) {
      this->pending_handler_ = handler;
      return;
    }
#endif
    // Nowhere for it to wait: create the server now, after the waiting handler to keep the order
    this->create_server_();
  }
  this->server_->addHandler(handler);
}

void WebServerBase::create_server_() {
  this->server_ = new AsyncWebServer(this->port_);
#if defined(USE_ESP32) && defined(USE_WEBSERVER_SSL)
  this->server_->set_ssl_credentials(this->ssl_certificate_, this->ssl_private_key_);
#endif
  // All content is controlled and created by user - so allowing all origins is fine here.
  // NOTE: Currently 1 header. If more are added, update in __init__.py:
  //   cg.add_define("WEB_SERVER_DEFAULT_HEADERS_COUNT", 1)
  DefaultHeaders::Instance().addHeader(ESPHOME_F("Access-Control-Allow-Origin"), ESPHOME_F("*"));
#ifdef USE_WEBSERVER_BASE_PENDING_HANDLER
  if (this->pending_handler_ != nullptr)
    this->server_->addHandler(this->pending_handler_);
#endif
}

}  // namespace esphome::web_server_base
#endif
