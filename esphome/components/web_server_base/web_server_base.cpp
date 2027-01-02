#include "web_server_base.h"

#include <cinttypes>
#include <cstring>

#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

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
    // Every upload or body chunk is checked; the first rejection already answered.
    if (request->isSent())
      return false;
#if USE_ESP32
    request->requestAuthentication();
#else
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

#ifdef USE_ESP8266
ESPHOME_LOG_TAG(TAG, "web_server_base");

// The library does not check its allocations for a request and its answer: when one fails, the board restarts.
// Measured: 54 of 55 restarts followed a request accepted with 4,064 bytes free or less, and none happened with this
// limit.
static constexpr uint32_t MIN_FREE_HEAP_FOR_REQUEST = 5120;
static constexpr uint32_t RX_TIMEOUT_S = 3;

class HeapCheckedWebServer final : public AsyncWebServer {
 public:
  explicit HeapCheckedWebServer(uint16_t port) : AsyncWebServer(port) {
    // Same as the library's callback (WebServer.cpp), plus the heap check
    this->_server.onClient(
        [](void *server, AsyncClient *client) {
          client->setRxTimeout(RX_TIMEOUT_S);
          const uint32_t free_heap = ESP.getFreeHeap();  // NOLINT(readability-static-accessed-through-instance)
          if (free_heap >= MIN_FREE_HEAP_FOR_REQUEST &&
              AsyncWebServerRequest::create(static_cast<AsyncWebServer *>(server), client))
            return;
          // Verbose only: browsers retry, and sending the line to a log client takes memory too
          ESP_LOGV(TAG, "Closed a connection, %" PRIu32 " bytes of heap free", free_heap);
          client->abort();
          delete client;  // NOLINT(cppcoreguidelines-owning-memory)
        },
        this);
  }
};
#endif

void WebServerBase::create_server_() {
#ifdef USE_ESP8266
  this->server_ = new HeapCheckedWebServer(this->port_);
#else
  this->server_ = new AsyncWebServer(this->port_);
#endif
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
